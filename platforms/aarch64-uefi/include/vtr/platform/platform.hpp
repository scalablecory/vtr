// The AArch64 UEFI platform (decisions 0018, 0036): the composition root for no-OS images
// on QEMU's virt machine (AAVMF firmware). It takes the firmware handoff, reads the device
// tree the firmware publishes, exits boot services (hal/uefi), sets up the machine
// (hal/aarch64: exception vectors, identity page tables, GICv2 with v2m MSIs, the generic
// timer, the PL011 console) and the memory map, then calls the application's
// `vtr::platform::app_main`. One core, interrupts handled by `exec::interrupt_source`.
// Compositions that run on every platform use the arch-neutral names at the end.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <vtr/aarch64/aarch64.hpp>
#include <vtr/allocators/paging.hpp>
#include <vtr/allocators/provider.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/uefi/gop.hpp>
#include <vtr/uefi/rtc.hpp>

namespace vtr::platform {

// --- the machine (hal/aarch64) --------------------------------------------------------------
namespace cpu = aarch64::cpu;
using aarch64::console_try_again;
using aarch64::counter_clock;
using aarch64::counter_hz;
using aarch64::cpu_entropy;
using aarch64::device_mmio;
using aarch64::format;
using aarch64::gic_lines;
using aarch64::identity_dma;
using aarch64::idle_source;
using aarch64::main_stack_bytes;
using aarch64::map_mmio;
using aarch64::msi_for_line;
using aarch64::msi_lines;
using aarch64::msi_message;
using aarch64::print;
using aarch64::self_interrupt;
using aarch64::serial_console;
using aarch64::set_interrupt_sink;
using aarch64::vformat;
using aarch64::vprint;
using aarch64::write;

// --- memory --------------------------------------------------------------------------------
// Physical memory, identity mapped, as on x86_64-uefi (its chunks, the system pages that
// grow from it, and its callers): every conventional region, the largest
// memory_regions_max of them, largest first.
inline constexpr std::size_t memory_regions_max = 32;
using memory_provider = alloc::region_provider<memory_regions_max>;
memory_provider& memory() noexcept;
// The page sizes that map memory(), for alloc::mapped_provider. A region's ends keep its
// gibibyte from being one block, so 1 GiB is not promised.
inline constexpr alloc::page_size_set mapped_page_sizes{4096, alloc::huge_page_2m};
// The running core's default-pool counters, as on x86_64-uefi.
struct frame_counters {
  std::size_t allocations = 0, fallbacks = 0, in_use = 0, largest = 0;
};
frame_counters default_frames() noexcept;

// --- cores (decision 0037; src/smp.cpp, linked only into images that start cores) ----------
// The boot core and the seven a GICv2 can route to.
inline constexpr unsigned max_cores = 1 + aarch64::max_started_cores;
// The device tree's cpu nodes, the boot core included, at most max_cores.
unsigned cores() noexcept;
// This core's index: 0 for the boot core, 1 to n - 1 for the cores start_cores started.
using aarch64::this_core;
// The firmware's id of this core (MPIDR_EL1's affinity fields).
inline std::uint64_t this_core_id() noexcept { return aarch64::this_mpidr(); }
using aarch64::interrupt_counts;
using aarch64::interrupts_taken;
using core_main = void (*)(unsigned core) noexcept;
// As on x86_64-uefi: starts up to n - 1 more cores running main(core), memory from
// memory(), once, from the boot core. The v2m interrupt lines are shared out among the n
// cores (aarch64::start_cores): the boot core's drivers must use lines below
// interrupt_lines{}.lines() as it is after the start. Returns the cores running, the boot
// core included.
unsigned start_cores(unsigned n, core_main main) noexcept;
// As on x86_64-uefi: raises `line` on core `core` from any core (the cross-core doorbell).
using aarch64::interrupt_core;

// --- display (uefi-common's display.cpp: in an image that links vtr::platform-display) ------
using aarch64::map_write_combining;
// As on x86_64-uefi: the firmware's framebuffer, mapped Normal Non-cacheable on the first
// call and described for text_grid, or why there is none. Call first on the boot core,
// before start_cores.
std::expected<text_grid::framebuffer_view, uefi::display_absent> display() noexcept;

// --- real-time clock ------------------------------------------------------------------------
// As on x86_64-uefi: the real-time clock now as UTC seconds since 1970, or why there is
// none. Here the platform does not keep the runtime services mapped after ExitBootServices,
// so it reads the clock AAVMF's GetTime reads: the device tree's PL031 (hal/arm pl031.hpp),
// mapped on the first call (the boot core's, before start_cores: a first call on another
// core panics). No PL031 node, or one that is not a running PL031, is no_clock; one that
// cannot be mapped device_error. Linked only into an image that calls it.
std::expected<std::int64_t, uefi::rtc_absent> rtc_seconds() noexcept;

// --- boot information ----------------------------------------------------------------------
struct boot_info {
  std::uint64_t dtb = 0; // the device tree the firmware published
  std::uint64_t conventional_bytes = 0;
  unsigned memory_regions = 0;
  unsigned memory_map_allocations = 0;
  unsigned cpus = 0;                     // CPU nodes in the device tree
  std::uint64_t ecam = 0, ecam_size = 0; // the PCIe host bridge's configuration window
  // Its memory windows (`ranges`, 32- and 64-bit memory; I/O space is not used), and
  // those past pci::host_bridge::max_windows, which are left out.
  pci::host_bridge pci_bridge{};
  unsigned pci_windows_ignored = 0;
  // Counter values (CNTVCT_EL0) at each stage.
  std::uint64_t counter_entry = 0, counter_exit_boot = 0, counter_ready = 0;
};
const boot_info& info() noexcept;
void print_boot_timing() noexcept;
// Prints the calls that lead here (platforms/x86_64-uefi's platform.hpp has the contract).
// After interrupted code it prints that the next lines can be wrong: on 64-bit Arm the
// compiler does not describe the stack in a function's first and last instructions.
void print_trace() noexcept;

// --- end of run ----------------------------------------------------------------------------
// Signals the result to a QEMU test harness (semihosting exit status 33 for 0, 35
// otherwise, the statuses x86_64-uefi's isa-debug-exit gives; skipped without
// semihosting) and powers off through PSCI SYSTEM_OFF.
[[noreturn]] void finish(int status) noexcept;
int app_main() noexcept;

// --- the arch-neutral names (decision 0036) ------------------------------------------------
using clock = counter_clock;
using entropy = cpu_entropy;
using interrupt_lines = gic_lines;
using mmio = device_mmio;
using config_access = pci::ecam_access;
// ECAM over the device tree's host bridge, mapped on first use (the boot core's, before
// start_cores: a first use on another core panics); reads all ones (no devices) if there
// is none or it cannot be mapped.
config_access pci_config() noexcept;
// Where BARs are seen by the CPU: the device tree's host bridge windows (decision 0039).
inline const pci::host_bridge& pci_bridge() noexcept { return info().pci_bridge; }
inline void disable_interrupts() noexcept { cpu::irq_disable(); }

} // namespace vtr::platform
