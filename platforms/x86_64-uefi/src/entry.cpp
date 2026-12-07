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
extern alloc::free_list_heap* heap;
extern std::uint64_t timer_interrupts, device_interrupts;

namespace {
boot_info boot{};
uefi::runtime_services* runtime = nullptr;
alignas(16) std::byte memory_map[64 * 1024];
alignas(alloc::span_provider) std::byte provider_storage[sizeof(alloc::span_provider)];
alignas(alloc::free_list_heap) std::byte heap_storage[sizeof(alloc::free_list_heap)];
alloc::span_provider* provider = nullptr;
constexpr std::size_t heap_bytes = 16u << 20;

struct map_view {
  std::uint64_t size = 0, desc_size = 0;
  template <class F>
  void each(F&& f) const {
    for (std::uint64_t off = 0; off + desc_size <= size; off += desc_size)
      f(*reinterpret_cast<const uefi::memory_descriptor*>(memory_map + off));
  }
};

std::uint64_t calibrate_tsc(uefi::boot_services* bs) noexcept {
  // Leaf 0x15 when the hypervisor or CPU reports it, otherwise firmware Stall().
  auto l15 = cpu::cpuid(0, 0).eax >= 0x15 ? cpu::cpuid(0x15) : cpu::cpuid_result{};
  if (l15.eax && l15.ebx && l15.ecx)
    return static_cast<std::uint64_t>(l15.ecx) * l15.ebx / l15.eax;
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
    if (d.type <= uefi::max_type && d.type != 0 && d.type != 5 && d.type != 6 && d.type != 11 &&
        e > end && d.type != 12)
      end = e;
  });
  return end;
}

void setup_memory(const map_view& m) noexcept {
  std::uint64_t best_start = 0, best_pages = 0;
  m.each([&](const uefi::memory_descriptor& d) {
    if (d.type == uefi::conventional && d.pages > best_pages && d.physical_start >= (1u << 20)) {
      best_start = d.physical_start;
      best_pages = d.pages;
    }
  });
  if (best_pages * 4096 < 2 * heap_bytes)
    panic("not enough conventional memory");
  auto* base = reinterpret_cast<std::byte*>(best_start);
  heap = new (heap_storage) alloc::free_list_heap(std::span<std::byte>(base, heap_bytes));
  provider = new (provider_storage)
      alloc::span_provider(std::span<std::byte>(base + heap_bytes, best_pages * 4096 - heap_bytes));
}
} // namespace
} // namespace vtr::platform::detail

namespace vtr::platform {

const boot_info& info() noexcept { return detail::boot; }
alloc::span_provider& memory() noexcept { return *detail::provider; }

void print_boot_timing() noexcept {
  auto ms = [](std::uint64_t t) {
    std::uint64_t us = detail::tsc_to_ns(t) / 1000;
    return us;
  };
  const auto& b = detail::boot;
  print("boot: firmware %llu.%03llu ms, platform %llu us, total %llu.%03llu ms\n",
        static_cast<unsigned long long>(ms(b.tsc_entry) / 1000),
        static_cast<unsigned long long>(ms(b.tsc_entry) % 1000),
        static_cast<unsigned long long>(ms(b.tsc_ready - b.tsc_entry)),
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

extern "C" __attribute__((ms_abi)) std::uint64_t efi_main(void* image, uefi::system_table* st) {
  detail::boot.tsc_entry = cpu::rdtsc();
  detail::console_init();
  print("\nvtr: x86-64 UEFI platform\n");
  uefi::boot_services* bs = st->boot;
  detail::runtime = st->runtime;
  if (!(cpu::cpuid(0x80000007).edx & (1u << 8)))
    print("vtr: warning: TSC not reported invariant\n");
  detail::set_tsc_frequency(detail::calibrate_tsc(bs));
  for (std::uint64_t i = 0; i < st->table_entries; ++i)
    if (st->configuration[i].vendor == uefi::acpi20_table)
      detail::boot.rsdp = reinterpret_cast<std::uint64_t>(st->configuration[i].table);

  // Exit boot services. The map key changes whenever the firmware allocates, so retry.
  detail::map_view m;
  for (int attempt = 0;; ++attempt) {
    std::uint64_t size = sizeof detail::memory_map, key = 0, dsize = 0;
    std::uint32_t dver = 0;
    if (bs->get_memory_map(&size, reinterpret_cast<uefi::memory_descriptor*>(detail::memory_map),
                           &key, &dsize, &dver) != uefi::success)
      vtr::panic("GetMemoryMap failed");
    m = {size, dsize};
    if (bs->exit_boot_services(image, key) == uefi::success)
      break;
    if (attempt > 4)
      vtr::panic("ExitBootServices failed");
  }
  cpu::cli();
  detail::boot.tsc_exit_boot = cpu::rdtsc();

  const std::uint64_t ram_end = detail::validate(m);
  detail::setup_cpu(ram_end);
  detail::setup_memory(m);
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
  detail::boot.tsc_ready = cpu::rdtsc();
  cpu::sti();
  finish(app_main());
}
