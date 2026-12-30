// The x86-64 UEFI platform (decision 0018): the composition root for no-OS images.
//
// The platform owns the machine: it takes the firmware handoff, exits boot services
// (hal/uefi), sets up the CPU (hal/x86_64: GDT, IDT, identity page tables, the x2APIC with
// a TSC-deadline timer, COM1) and the memory map, then calls the application's
// `vtr::platform::app_main`. Everything here runs on one core with interrupts handled by
// `exec::interrupt_source`. The machine services keep their names here (decision 0025), so
// compositions name `platform::` and not the backends.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <vtr/allocators/paging.hpp>
#include <vtr/allocators/provider.hpp>
#include <vtr/uefi/gop.hpp>
#include <vtr/uefi/rtc.hpp>
#include <vtr/x86_64/x86_64.hpp>

namespace vtr::uefi {
struct memory_map; // vtr/uefi/memory_map.hpp
}

namespace vtr::platform {

// --- the machine (hal/x86_64) ---------------------------------------------------------------
namespace cpu = x86_64::cpu;
// Serial console (COM1).
using x86_64::console_try_again;
using x86_64::format;
using x86_64::print;
using x86_64::serial_console;
using x86_64::vformat;
using x86_64::vprint;
using x86_64::write;
// Time.
using x86_64::tsc_clock;
using x86_64::tsc_hz;
// Entropy.
using x86_64::cpu_entropy;
using x86_64::x86_rng;
// Stacks.
using x86_64::main_stack_bytes;
// Interrupts.
using x86_64::apic_lines;
using x86_64::idle_source;
using x86_64::msi_for_line;
using x86_64::msi_lines;
using x86_64::msi_message;
using x86_64::msi_vector_base;
using x86_64::self_interrupt;
using x86_64::set_interrupt_sink;
using x86_64::timer_vector;
// Devices.
using x86_64::identity_dma;
using x86_64::map_mmio;
using x86_64::port_config_access;
using x86_64::uncached_mmio;
namespace detail {
using x86_64::map_firmware;
using x86_64::page_uncached;
} // namespace detail

// --- the arch-neutral names (decision 0036): what a composition that runs on every
// platform uses; aarch64-uefi gives the same names its own types --------------------------
using clock = tsc_clock;
using entropy = cpu_entropy;
using interrupt_lines = apic_lines;
using mmio = uncached_mmio;
using config_access = x86_64::pci_config_access;
// ECAM over the MCFG's segment-0 window (mapped uncached on the first call, which must be
// the boot core's before start_cores: a first call on another core panics), ports for
// buses outside it, ports alone without an MCFG.
config_access pci_config() noexcept;
// Where BARs are seen by the CPU: at their bus addresses on a PC (decision 0039).
inline const pci::host_bridge& pci_bridge() noexcept {
  static constexpr pci::host_bridge identity = pci::host_bridge::identity();
  return identity;
}
inline void disable_interrupts() noexcept { cpu::cli(); }

// --- memory --------------------------------------------------------------------------------
// Physical memory, identity mapped: every conventional region above 1 MiB, the largest
// memory_regions_max of them, largest first; an allocation comes from one region
// (nothing spans two) and occupies whole chunks of VTR_ALLOC_PAGE_CHUNK_BYTES, aligned to
// it. The system pages (decision 0113: the page heap behind the default coroutine frame
// allocator and every allocator of the family) take their chunks from it as they grow and
// give wholly free ones back; anything smaller than a chunk (a DMA ring, a buffer) comes
// from alloc::pages instead. Not synchronized: once other cores run, only the system page
// heap (under its lock) calls it.
inline constexpr std::size_t memory_regions_max = 32;
using memory_provider = alloc::region_provider<memory_regions_max>;
memory_provider& memory() noexcept;
// The page sizes that map memory(), for alloc::mapped_provider. The identity map starts in
// 1 GiB pages, but mapping a device range inside one breaks it into 2 MiB pages, so 1 GiB
// is not promised.
inline constexpr alloc::page_size_set mapped_page_sizes{4096, alloc::huge_page_2m};
// The running core's default-pool counters (alloc::default_pool::stats()): frames and
// other blocks allocated, those too large for a bucket (sent to pages: "fallbacks"), in
// use (allocated less freed on this core: a block freed on another core counts as freed
// there), and the largest block taken, in bytes. Every default-pool block counts, not
// only frames.
struct frame_counters {
  std::size_t allocations = 0, fallbacks = 0, in_use = 0, largest = 0;
};
frame_counters default_frames() noexcept;

// --- cores (decision 0037; src/smp.cpp, linked only into images that start cores) ----------
// The toolchain's VTR_MAX_CORES (cmake -DVTR_MAX_CORES=n, 16 by default; the
// kvm-x86_64-1core preset builds with 1, so the allocators have no multi-core path).
#ifndef VTR_MAX_CORES
#define VTR_MAX_CORES 16
#endif
inline constexpr unsigned max_cores = VTR_MAX_CORES;
static_assert(max_cores >= 1);
// The cores the firmware's MADT marks enabled, the boot core included, at most max_cores
// (1 without an MADT).
unsigned cores() noexcept;
// This core's index: 0 for the boot core, 1 to n - 1 for the cores start_cores started.
using x86_64::this_core;
// The firmware's id of this core (the APIC id).
inline std::uint32_t this_core_id() noexcept { return x86_64::this_apic_id(); }
// Interrupts this core has taken.
using x86_64::interrupt_counts;
using x86_64::interrupts_taken;
using core_main = void (*)(unsigned core) noexcept;
// Starts up to n - 1 more cores (n at most cores()), each running main(core) with
// interrupts enabled on its own main_stack_bytes stack; each sets its own interrupt sink
// and runs its own executor. Their memory comes from memory(). Call once, from the boot
// core, after the drivers' MMIO mappings (no page mapping may change afterwards). Returns
// the number of cores running, the boot core included; a core that does not answer is
// skipped (its index goes to the next).
unsigned start_cores(unsigned n, core_main main) noexcept;
// Raises interrupt line `line` on core `core` (an IPI to its APIC id), from any core:
// the cross-core doorbell. A running core takes it in its own sink, and wakes from its
// idle wait; stores before the call are visible to it then. Reaches the started cores
// once start_cores has returned. False for a core not running or a line past msi_lines.
bool interrupt_core(unsigned core, unsigned line) noexcept;

// --- display (uefi-common's display.cpp: in an image that links vtr::platform-display) ------
using x86_64::map_write_combining;
// The firmware's framebuffer (hal/uefi gop.hpp), in the mode it chose, mapped
// write-combining on the first call and described for text_grid; why there is none
// otherwise (no GOP, PixelBltOnly, not_linked in an image without the display entry).
// Call first on the boot core, before start_cores.
std::expected<text_grid::framebuffer_view, uefi::display_absent> display() noexcept;

// --- real-time clock ------------------------------------------------------------------------
// The firmware's real-time clock now, as UTC seconds since 1970 (hal/uefi rtc.hpp), or why
// there is none: GetTime through the runtime services, which the platform keeps mapped
// after ExitBootServices. Call on the boot core (the firmware's code is not reentrant).
// Linked only into an image that calls it.
std::expected<std::int64_t, uefi::rtc_absent> rtc_seconds() noexcept;

// --- boot information ----------------------------------------------------------------------
struct boot_info {
  std::uint64_t rsdp = 0;
  std::uint64_t low_page = 0; // a free 4 KiB page below 1 MiB (start_cores), or 0
  std::uint64_t conventional_bytes = 0;
  unsigned memory_regions = 0;
  unsigned memory_map_allocations = 0; // pool buffers taken for the firmware memory map
  // The firmware's memory map, validated, as it was when boot services ended.
  const uefi::memory_map* memory_map = nullptr;
  // TSC values at each stage.
  std::uint64_t tsc_entry = 0, tsc_calibrated = 0, tsc_exit_boot = 0, tsc_ready = 0;
};
const boot_info& info() noexcept;
// Prints the boot-stage timeline in milliseconds.
void print_boot_timing() noexcept;

// --- where the program is --------------------------------------------------------------------
// Prints the calls that lead here, the caller first, as a panic does:
// tools/symbolize/symbolize.py names them from the image's ELF file. From an interrupt handler
// it goes on into the code that was interrupted, marked "(interrupted)", and its callers. It
// changes nothing and takes no memory. An image that never calls it does not have it
// (platforms/uefi-common/src/trace.cpp).
void print_trace() noexcept;

// --- end of run ----------------------------------------------------------------------------
// Signals the result to a QEMU test harness (isa-debug-exit on port 0xf4, a no-op elsewhere)
// and powers off through UEFI runtime services.
[[noreturn]] void finish(int status) noexcept;
// Restarts the machine: a cold reset through UEFI runtime services, which boots the image
// again. Halts if the firmware left no runtime services. For an image that cannot recover by
// itself; nothing survives to the next boot, so its caller bounds how often that happens.
[[noreturn]] void reset() noexcept;

// Implemented by the application. Interrupts are enabled when it is called. Its return value
// is passed to finish().
int app_main() noexcept;

} // namespace vtr::platform
