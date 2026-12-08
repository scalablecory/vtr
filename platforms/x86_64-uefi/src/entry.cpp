// UEFI entry: firmware handoff, TSC calibration, memory map, ExitBootServices, then machine
// setup and the application.
#include <vtr/acpi/acpi.hpp>
#include <vtr/allocators/heap.hpp>
#include <vtr/platform/cpu.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/platform/uefi.hpp>

extern "C" {
using init_fn = void (*)();
extern init_fn __init_array_start[];
extern init_fn __init_array_end[];
}

namespace vtr::platform::detail {
void console_init() noexcept;
void set_tsc_frequency(std::uint64_t hz) noexcept;
std::uint64_t tsc_to_ns(std::uint64_t t) noexcept;
void setup_cpu(std::uint64_t ram_end) noexcept;
std::uint64_t main_stack_top() noexcept;
void allow_execute(std::uint64_t start, std::uint64_t pages) noexcept;
extern alloc::free_list_heap* heap;
extern std::uint64_t timer_interrupts, device_interrupts;

namespace {
boot_info boot{};
uefi::runtime_services* runtime = nullptr;
// constinit: filled before the static constructors run, which must not reset it.
constinit memory_provider provider;
alignas(alloc::free_list_heap) std::byte heap_storage[sizeof(alloc::free_list_heap)];
std::uint64_t regions_unused = 0; // conventional regions past memory_provider's capacity

// The firmware's memory map, in pool memory (EfiLoaderData, which stays ours after
// ExitBootServices).
struct map_view {
  const std::byte* base = nullptr;
  std::uint64_t size = 0, desc_size = 0;
  template <class F>
  void each(F&& f) const {
    for (std::uint64_t off = 0; off + desc_size <= size; off += desc_size)
      f(*reinterpret_cast<const uefi::memory_descriptor*>(base + off));
  }
};

// KVM's paravirtual clock (pvclock, Linux Documentation/virt/kvm/x86/msr.rst): the
// hypervisor publishes how it converts TSC ticks to nanoseconds, which gives the TSC
// frequency without timing anything. 0 when not under KVM or without the feature.
struct alignas(32) pvclock_time_info {
  std::uint32_t version;
  std::uint32_t pad0;
  std::uint64_t tsc_timestamp;
  std::uint64_t system_time;
  std::uint32_t tsc_to_system_mul;
  std::int8_t tsc_shift;
  std::uint8_t flags;
  std::uint8_t pad[2];
};
pvclock_time_info pvclock; // identity-mapped while boot services run

std::uint64_t kvmclock_tsc_hz() noexcept {
  const auto sig = cpu::cpuid(0x40000000);
  const bool kvm = sig.ebx == 0x4b4d564b && sig.ecx == 0x564b4d56 && sig.edx == 0x4d; // KVMKVMKVM
  if (!kvm || sig.eax < 0x40000001 || !(cpu::cpuid(0x40000001).eax & (1u << 3)))
    return 0; // no KVM_FEATURE_CLOCKSOURCE2
  constexpr std::uint32_t msr_kvm_system_time_new = 0x4b564d01;
  auto* p = static_cast<volatile pvclock_time_info*>(&pvclock);
  p->version = 0;
  cpu::wrmsr(msr_kvm_system_time_new, reinterpret_cast<std::uint64_t>(&pvclock) | 1);
  std::uint32_t mul = 0;
  std::int8_t shift = 0;
  for (int tries = 0; tries < 1000; ++tries) { // updated before the guest runs again
    const std::uint32_t v = p->version;
    if (v == 0 || (v & 1))
      continue;
    mul = p->tsc_to_system_mul;
    shift = p->tsc_shift;
    if (p->version == v)
      break;
  }
  cpu::wrmsr(msr_kvm_system_time_new, 0); // stop the updates: the page is not kept
  if (mul == 0)
    return 0;
  // ns = ((ticks << shift) * mul) >> 32, so Hz = 1e9 * 2^32 / (mul << shift).
  // 1e9 * 2^32 fits in 64 bits; no 128-bit division (none in this runtime).
  const std::uint64_t base = (std::uint64_t{1'000'000'000} << 32) / mul;
  return shift >= 0 ? base >> shift : base << -shift;
}

std::uint64_t calibrate_tsc(uefi::boot_services* bs) noexcept {
  // Leaf 0x15 when the hypervisor or CPU reports it, then KVM's clock parameters, otherwise
  // firmware Stall().
  auto l15 = cpu::cpuid(0, 0).eax >= 0x15 ? cpu::cpuid(0x15) : cpu::cpuid_result{};
  if (l15.eax && l15.ebx && l15.ecx)
    return static_cast<std::uint64_t>(l15.ecx) * l15.ebx / l15.eax;
  if (const std::uint64_t hz = kvmclock_tsc_hz())
    return hz;
  std::uint64_t best = ~0ull;
  for (int i = 0; i < 3; ++i) {
    std::uint64_t t0 = cpu::rdtsc();
    bs->stall(10'000);
    std::uint64_t d = cpu::rdtsc() - t0;
    if (d < best)
      best = d;
  }
  return best * 100;
}

// Validates the map and returns the end of RAM.
std::uint64_t validate(const map_view& m) noexcept {
  if (m.desc_size < sizeof(uefi::memory_descriptor) || m.size % m.desc_size)
    panic("malformed UEFI memory map");
  std::uint64_t end = 0;
  m.each([&](const uefi::memory_descriptor& d) {
    if (d.pages > (1ull << 40) || d.physical_start & 0xfff)
      panic("malformed UEFI memory descriptor");
    if (d.type == uefi::conventional) {
      boot.conventional_bytes += d.pages << 12;
      ++boot.memory_regions;
    }
    std::uint64_t e = d.physical_start + (d.pages << 12);
    // The end of RAM: reserved, runtime-services and memory-mapped I/O ranges do not count.
    const bool ram = d.type <= uefi::max_type && d.type != uefi::reserved &&
                     d.type != uefi::runtime_services_code &&
                     d.type != uefi::runtime_services_data && d.type != uefi::memory_mapped_io &&
                     d.type != uefi::memory_mapped_io_port_space;
    if (ram && e > end)
      end = e;
  });
  return end;
}

// Every conventional region above 1 MiB (the first MiB holds the null page and legacy
// areas) goes to the provider, largest first, so a large allocation finds the largest
// region; the heap is the provider's first allocation, `heap_bytes` as the composition
// chose.
void setup_memory(const map_view& m) noexcept {
  struct region {
    std::uint64_t start, pages;
  };
  region r[memory_regions_max]{};
  std::size_t n = 0;
  m.each([&](const uefi::memory_descriptor& d) {
    if (d.type != uefi::conventional)
      return;
    std::uint64_t start = d.physical_start, end = d.physical_start + (d.pages << 12);
    if (end <= (1u << 20))
      return;
    start = start < (1u << 20) ? (1u << 20) : start;
    const region x{start, (end - start) >> 12};
    // Keep the largest memory_regions_max, in descending order (insertion sort).
    std::size_t i = n < memory_regions_max ? n++ : memory_regions_max;
    if (i == memory_regions_max) {
      ++regions_unused;
      if (x.pages <= r[memory_regions_max - 1].pages)
        return;
      i = memory_regions_max - 1; // the smallest kept gives way
    }
    for (; i > 0 && r[i - 1].pages < x.pages; --i)
      r[i] = r[i - 1];
    r[i] = x;
  });
  for (std::size_t i = 0; i < n; ++i)
    provider.add({reinterpret_cast<std::byte*>(r[i].start), r[i].pages << 12});
  auto h = provider.allocate(heap_bytes, 4096);
  if (!h)
    panic("not enough conventional memory for the heap (heap_bytes)");
  heap = new (heap_storage) alloc::free_list_heap(*h);
}
} // namespace
} // namespace vtr::platform::detail

namespace vtr::platform {

const boot_info& info() noexcept { return detail::boot; }
memory_provider& memory() noexcept { return detail::provider; }

// The default; a composition replaces it with a definition of its own.
[[gnu::weak]] extern const std::size_t heap_bytes = 16u << 20;

void print_boot_timing() noexcept {
  auto ms = [](std::uint64_t t) {
    std::uint64_t us = detail::tsc_to_ns(t) / 1000;
    return us;
  };
  const auto& b = detail::boot;
  print("boot: firmware %llu.%03llu ms, platform %llu us (TSC calibration %llu us, exit from "
        "boot services %llu us, setup %llu us), total %llu.%03llu ms\n",
        static_cast<unsigned long long>(ms(b.tsc_entry) / 1000),
        static_cast<unsigned long long>(ms(b.tsc_entry) % 1000),
        static_cast<unsigned long long>(ms(b.tsc_ready - b.tsc_entry)),
        static_cast<unsigned long long>(ms(b.tsc_calibrated - b.tsc_entry)),
        static_cast<unsigned long long>(ms(b.tsc_exit_boot - b.tsc_calibrated)),
        static_cast<unsigned long long>(ms(b.tsc_ready - b.tsc_exit_boot)),
        static_cast<unsigned long long>(ms(b.tsc_ready) / 1000),
        static_cast<unsigned long long>(ms(b.tsc_ready) % 1000));
}

[[noreturn]] void finish(int status) noexcept {
  cpu::cli();
  print("vtr: finished with status %d (timer irqs %llu, device irqs %llu)\n", status,
        static_cast<unsigned long long>(detail::timer_interrupts),
        static_cast<unsigned long long>(detail::device_interrupts));
  cpu::outb(0xf4, status == 0 ? 0x10 : 0x11);
  if (detail::runtime)
    detail::runtime->reset_system(uefi::runtime_services::shutdown);
  for (;;)
    asm volatile("hlt");
}

} // namespace vtr::platform

using namespace vtr::platform;

namespace {
// The rest of the boot, on the image's own stack (see main_stack_bytes).
[[noreturn]] void run_on_main_stack(const detail::map_view* m) noexcept {
  detail::setup_memory(*m);
  for (auto* f = __init_array_start; f != __init_array_end; ++f)
    (*f)();

  vtr::acpi::tables acpi;
  unsigned cpus = 0;
  if (detail::boot.rsdp && acpi.init(detail::boot.rsdp))
    cpus = acpi.madt().processors;
  print("vtr: tsc %llu kHz, %llu MiB conventional memory in %u regions, %u cpu(s), rsdp 0x%llx\n",
        static_cast<unsigned long long>(tsc_hz() / 1000),
        static_cast<unsigned long long>(detail::boot.conventional_bytes >> 20),
        detail::boot.memory_regions, cpus, static_cast<unsigned long long>(detail::boot.rsdp));
  print("vtr: memory: %zu regions, %llu MiB, heap %llu KiB\n", memory().regions(),
        static_cast<unsigned long long>(memory().capacity() >> 20),
        static_cast<unsigned long long>(heap_bytes >> 10));
  if (detail::regions_unused)
    print("vtr: warning: %llu conventional regions past the first %zu not used\n",
          static_cast<unsigned long long>(detail::regions_unused), memory_regions_max);
  detail::boot.tsc_ready = cpu::rdtsc();
  cpu::sti();
  finish(app_main());
}
} // namespace

extern "C" __attribute__((ms_abi)) std::uint64_t efi_main(void* image, uefi::system_table* st) {
  detail::boot.tsc_entry = cpu::rdtsc();
  detail::console_init();
  print("\nvtr: x86-64 UEFI platform\n");
  uefi::boot_services* bs = st->boot;
  detail::runtime = st->runtime;
  if (!(cpu::cpuid(0x80000007).edx & (1u << 8)))
    print("vtr: warning: TSC not reported invariant\n");
  detail::set_tsc_frequency(detail::calibrate_tsc(bs));
  detail::boot.tsc_calibrated = cpu::rdtsc();
  for (std::uint64_t i = 0; i < st->table_entries; ++i)
    if (st->configuration[i].vendor == uefi::acpi20_table)
      detail::boot.rsdp = reinterpret_cast<std::uint64_t>(st->configuration[i].table);

  // Exit boot services. The first GetMemoryMap has no buffer and reports the size; the
  // buffer comes from the pool with room for the descriptors its own allocation and later
  // changes add, and is replaced by a larger one whenever a call finds it too small (the
  // memory allocation services stay usable after a failed ExitBootServices). The map key
  // changes whenever the firmware allocates, so ExitBootServices is retried.
  detail::map_view m;
  std::byte* buf = nullptr;
  std::uint64_t cap = 0;
  for (int attempt = 0;; ++attempt) {
    if (attempt > 8)
      vtr::panic("ExitBootServices failed");
    std::uint64_t size = cap, key = 0, dsize = 0;
    std::uint32_t dver = 0;
    const uefi::status s = bs->get_memory_map(
        &size, reinterpret_cast<uefi::memory_descriptor*>(buf), &key, &dsize, &dver);
    if (s == uefi::buffer_too_small) {
      if (buf)
        (void)bs->free_pool(buf);
      cap = size + 8 * (dsize ? dsize : sizeof(uefi::memory_descriptor));
      void* p = nullptr;
      if (bs->allocate_pool(uefi::loader_data, cap, &p) != uefi::success)
        vtr::panic("AllocatePool for the memory map failed");
      buf = static_cast<std::byte*>(p);
      ++detail::boot.memory_map_allocations;
      continue;
    }
    if (s != uefi::success)
      vtr::panic("GetMemoryMap failed");
    m = {buf, size, dsize};
    if (bs->exit_boot_services(image, key) == uefi::success)
      break;
  }
  cpu::cli();
  detail::boot.tsc_exit_boot = cpu::rdtsc();

  const std::uint64_t ram_end = detail::validate(m);
  detail::setup_cpu(ram_end);
  m.each([](const uefi::memory_descriptor& d) {
    if (d.type == uefi::runtime_services_code)
      detail::allow_execute(d.physical_start, d.pages);
  });
  // Leave the firmware's stack (`m` stays readable: boot-services memory is not reused).
  // The call pushes the return address, so the callee starts with rsp = 8 mod 16 as the
  // ABI requires.
  asm volatile("mov %0, %%rsp\n\t"
               "call *%1" ::"r"(detail::main_stack_top()),
               "r"(&run_on_main_stack), "D"(&m)
               : "memory");
  __builtin_unreachable();
}
