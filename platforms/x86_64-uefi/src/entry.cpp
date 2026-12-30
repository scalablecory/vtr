// UEFI entry: firmware handoff, TSC calibration, memory map, ExitBootServices, then machine
// setup and the application. The firmware rules are hal/uefi's, the CPU's hal/x86_64's;
// this file puts them in order and owns the memory provider and the system pages.
#include <atomic>
#include <vtr/acpi/acpi.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/uefi/exit_boot.hpp>
#include <vtr/uefi/memory_map.hpp>
#include <vtr/uefi/rtc.hpp>
#include <vtr/uefi/uefi.hpp>

extern "C" {
using init_fn = void (*)();
extern init_fn __init_array_start[];
extern init_fn __init_array_end[];
extern char __text_start[], __rodata_start[], __data_start[]; // tools/image-builder/uefi.ld
}

namespace vtr::platform::detail {
namespace {
boot_info boot{};
uefi::runtime_services* runtime = nullptr;
// constinit: filled before the static constructors run, which must not reset it. Its
// chunk is the system page heap's (decision 0113 item 3).
constinit memory_provider provider{alloc::page_bytes, VTR_ALLOC_PAGE_CHUNK_BYTES};
std::uint64_t regions_unused = 0; // conventional regions past memory_provider's capacity

// Validates the map (a malformed one is fatal) and returns the end of RAM.
std::uint64_t validate(const uefi::memory_map& m) noexcept {
  const auto s = uefi::validate(m);
  if (!s)
    panic(uefi::describe(s.error()));
  boot.conventional_bytes = s->conventional_bytes;
  boot.memory_regions = s->conventional_regions;
  return s->ram_end;
}

// Every conventional region above 1 MiB (the first MiB holds the null page and legacy
// areas) goes to the provider, largest first, so a large allocation finds the largest
// region. The system pages (decision 0040: coroutine frames and the allocator family)
// take chunks from it as they grow (decision 0113; uefi-common's runtime.cpp).
void setup_memory(const uefi::memory_map& m) noexcept {
  // Nothing above what the page tables map (x86_64::max_mapped_ram).
  const auto sel = uefi::select_conventional<memory_regions_max>(m, std::uint64_t{1} << 20,
                                                                 x86_64::max_mapped_ram);
  regions_unused = sel.unused;
  for (std::size_t i = 0; i < sel.count; ++i)
    provider.add({reinterpret_cast<std::byte*>(sel.regions[i].start), sel.regions[i].pages << 12});
}
} // namespace
} // namespace vtr::platform::detail

namespace vtr::platform {

const boot_info& info() noexcept { return detail::boot; }
memory_provider& memory() noexcept { return detail::provider; }

config_access pci_config() noexcept {
  // Found and mapped once, by the boot core before other cores start (mapping changes
  // pages, and `cached` is written unguarded): a first call from another core is refused
  // (review P9D-12). Later calls, from any core, read what the first published.
  static config_access cached;
  static std::atomic<bool> looked{false};
  if (looked.load(std::memory_order_acquire))
    return cached;
  if (this_core() != 0)
    panic("pci_config: the first call is the boot core's, before start_cores");
  const auto publish = [] {
    looked.store(true, std::memory_order_release);
    return cached;
  };
  vtr::acpi::tables acpi;
  if (!detail::boot.rsdp || !acpi.init(detail::boot.rsdp))
    return publish();
  const auto w = acpi.mcfg(0);
  if (w.base == 0)
    return publish();
  const std::uint64_t from = w.base + (std::uint64_t{w.first_bus} << 20);
  const std::uint64_t size = (std::uint64_t{w.last_bus} - w.first_bus + 1) << 20;
  if (!map_mmio(phys_addr{from}, size)) {
    print("vtr: warning: the MCFG's ECAM window (0x%llx, %llu MiB) cannot be mapped; PCI "
          "configuration goes through ports\n",
          static_cast<unsigned long long>(from), static_cast<unsigned long long>(size >> 20));
    return publish();
  }
  cached = {static_cast<std::uintptr_t>(w.base), w.first_bus, w.last_bus};
  return publish();
}

std::expected<std::int64_t, uefi::rtc_absent> rtc_seconds() noexcept {
  if (detail::runtime == nullptr)
    return std::unexpected(uefi::rtc_absent::no_clock);
  return uefi::read_rtc(*detail::runtime);
}

void print_boot_timing() noexcept {
  auto ms = [](std::uint64_t t) {
    std::uint64_t us = x86_64::tsc_to_ns(t) / 1000;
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
  const auto irqs = x86_64::interrupts_taken();
  print("vtr: finished with status %d (timer irqs %llu, device irqs %llu)\n", status,
        static_cast<unsigned long long>(irqs.timer), static_cast<unsigned long long>(irqs.device));
  cpu::outb(0xf4, status == 0 ? 0x10 : 0x11);
  if (detail::runtime)
    detail::runtime->reset_system(uefi::runtime_services::shutdown);
  for (;;)
    asm volatile("hlt");
}

[[noreturn]] void reset() noexcept {
  cpu::cli();
  if (detail::runtime)
    detail::runtime->reset_system(uefi::runtime_services::cold);
  for (;;)
    asm volatile("hlt");
}

} // namespace vtr::platform

using namespace vtr::platform;

namespace {
// The rest of the boot, on the image's own stack (see main_stack_bytes).
[[noreturn]] void run_on_main_stack(const vtr::uefi::memory_map* m) noexcept {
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
  print("vtr: memory: %zu regions, %llu MiB\n", memory().regions(),
        static_cast<unsigned long long>(memory().capacity() >> 20));
  if (detail::regions_unused)
    print("vtr: warning: %llu conventional regions past the first %zu not used\n",
          static_cast<unsigned long long>(detail::regions_unused), memory_regions_max);
  detail::boot.tsc_ready = cpu::rdtsc();
  cpu::sti();
  finish(app_main());
}
} // namespace

extern "C" __attribute__((ms_abi)) std::uint64_t efi_main(void* image,
                                                          vtr::uefi::system_table* st) {
  namespace uefi = vtr::uefi;
  namespace x86_64 = vtr::x86_64;
  detail::boot.tsc_entry = cpu::rdtsc();
  x86_64::console_init();
  print("\nvtr: x86-64 UEFI platform\n");
  uefi::boot_services* bs = st->boot;
  detail::runtime = st->runtime;
  if (!(cpu::cpuid(0x80000007).edx & (1u << 8)))
    print("vtr: warning: TSC not reported invariant\n");
  const std::uint64_t tsc_hz =
      x86_64::calibrate_tsc([bs](std::uint64_t us) { return bs->stall(us) == uefi::success; });
  if (tsc_hz == 0)
    vtr::panic("TSC frequency unknown: not reported, and the firmware's Stall failed");
  x86_64::set_tsc_frequency(tsc_hz);
  detail::boot.tsc_calibrated = cpu::rdtsc();
  detail::boot.rsdp = uefi::find_rsdp(*st);

  // Exit boot services (hal/uefi exit_boot.hpp: the retry rules, tested on the host). After
  // a failed ExitBootServices no pool service is called (UEFI 2.10 7.4).
  uefi::boot_firmware fw{bs, image};
  const uefi::exit_boot_result exited = uefi::exit_boot_services(fw);
  if (exited.failure)
    vtr::panic(exited.failure);
  detail::boot.memory_map_allocations = exited.allocations;
  const uefi::memory_map m{exited.map, exited.size, exited.desc_size};
  detail::boot.memory_map = &m; // on the firmware's stack, whose memory is not given out
  cpu::cli();
  detail::boot.tsc_exit_boot = cpu::rdtsc();

  const std::uint64_t ram_end = detail::validate(m);
  // A free page below 1 MiB for the core-start trampoline (SIPI starts a core there); the
  // memory provider takes nothing below 1 MiB, so it stays free. Not page 0 (the null page).
  m.each([](const uefi::memory_descriptor& d) {
    if (d.type == uefi::conventional && !detail::boot.low_page && d.pages &&
        d.physical_start < 0x100000) {
      const std::uint64_t p = d.physical_start ? d.physical_start : 0x1000;
      if (p + 4096 <= d.physical_start + (d.pages << 12) && p + 4096 <= 0x100000)
        detail::boot.low_page = p;
    }
  });
  // Our page tables make the firmware's code not executable until allow_execute below: a panic
  // in between halts, as calling ResetSystem would fault, and panic, again and again.
  detail::runtime = nullptr;
  x86_64::setup_cpu(ram_end, {reinterpret_cast<std::uint64_t>(__text_start),
                              reinterpret_cast<std::uint64_t>(__rodata_start),
                              reinterpret_cast<std::uint64_t>(__data_start)});
  // Firmware ranges used after boot are mapped wherever they are (above RAM and 4 GiB
  // too: ResetSystem's code, the RSDP); a runtime-services range that cannot be is fatal,
  // as calling into it would fault. Then runtime code may execute. Before that, the RAM that
  // firmware may put beside the devices below 4 GiB, which is uncached until map_ram is told.
  std::uint64_t uncached = 0;
  uefi::each_ram_range(
      m, [&](const uefi::region& r) { uncached += x86_64::map_ram(r.start, r.pages); });
  if (uncached != 0)
    print("vtr: warning: %llu pages of RAM below 4 GiB are not cached, and slow: the page tables "
          "have no room for their edges\n",
          static_cast<unsigned long long>(uncached));
  m.each([](const uefi::memory_descriptor& d) {
    if (!uefi::firmware_type(d.type))
      return;
    if (!x86_64::map_firmware(d.physical_start, d.pages) &&
        (d.type == uefi::runtime_services_code || d.type == uefi::runtime_services_data))
      vtr::panic("UEFI runtime services beyond the page tables");
    if (d.type == uefi::runtime_services_code)
      x86_64::allow_execute(d.physical_start, d.pages);
  });
  detail::runtime = st->runtime;
  // Leave the firmware's stack (`m` stays readable: boot-services memory is not reused).
  // The call pushes the return address, so the callee starts with rsp = 8 mod 16 as the
  // ABI requires.
  asm volatile("mov %0, %%rsp\n\t"
               "call *%1" ::"r"(x86_64::main_stack_top()),
               "r"(&run_on_main_stack), "D"(&m)
               : "memory");
  __builtin_unreachable();
}
