// The AArch64 kernel-image platform (decision 0048): the composition root for no-OS
// images that a board's firmware enters the way it enters a Linux kernel (the arm64
// `Image` header, the device tree's address in x0): the Raspberry Pi firmware's
// kernel8.img, and QEMU's -kernel on raspi3b, raspi4b, virt and xlnx-zcu102. It reads
// the CPU's exception level and drops from EL2 to EL1, relocates itself, reads the device
// tree (board.hpp: every address from it), sets up the machine (hal/aarch64: vectors,
// identity page tables, the generic timer; a GICv2, or the BCM2836 per-core controller
// with the BCM2835 one chained to it), the console (PL011, BCM2835 mini UART or Cadence
// UART) and the memory the tree names, then calls the application's
// `vtr::platform::app_main`. One core.
//
// The arch-neutral names at the end are decision 0036's, as on aarch64-uefi.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/aarch64/aarch64.hpp>
#include <vtr/allocators/provider.hpp>
#include <vtr/devicetree/devicetree.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/platform/board.hpp>

namespace vtr::platform {

// --- the machine (hal/aarch64) --------------------------------------------------------------
namespace cpu = aarch64::cpu;
using aarch64::counter_clock;
using aarch64::counter_hz;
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
using aarch64::noncoherent_dma;
using aarch64::print;
using aarch64::self_interrupt;
using aarch64::serial_console;
using aarch64::set_interrupt_sink;
using aarch64::vformat;
using aarch64::vprint;
using aarch64::write;

// --- memory --------------------------------------------------------------------------------
// The device tree's memory, less the image, the tree, the first 64 KiB (address 0 stays
// unmapped, and the firmware's spin tables are there) and the platform heap.
inline constexpr std::size_t memory_regions_max = 16;
using memory_provider = alloc::region_provider<memory_regions_max>;
memory_provider& memory() noexcept;
// Bytes of the system pages (the default coroutine frame allocator's and the allocator
// family's, decision 0040); 16 MiB unless the composition defines its own.
extern const std::size_t heap_bytes;
struct frame_counters {
  std::size_t allocations = 0, fallbacks = 0, in_use = 0, largest = 0;
};
frame_counters default_frames() noexcept;

// --- cores ---------------------------------------------------------------------------------
// One core for now: starting the others by spin table (raspi) or PSCI is a phase-13b
// item still open.
inline constexpr unsigned max_cores = 1;
using aarch64::this_core;
inline std::uint64_t this_core_id() noexcept { return aarch64::this_mpidr(); }
using aarch64::interrupt_counts;
using aarch64::interrupts_taken;

// --- boot information ----------------------------------------------------------------------
struct boot_info {
  std::uint64_t dtb = 0, dtb_size = 0; // the tree the firmware passed in x0
  unsigned entry_el = 0;               // the exception level the firmware entered at
  std::uint64_t image_start = 0, image_end = 0;
  std::uint64_t memory_bytes = 0; // in memory() before the heap was taken
  board::description board{};
  std::uint64_t ecam = 0, ecam_size = 0;
  pci::host_bridge pci_bridge{};
  std::uint64_t counter_entry = 0, counter_ready = 0;
};
const boot_info& info() noexcept;
// The device tree, parsed (valid for the whole run: the tree's memory is not reused).
const devicetree::blob& tree() noexcept;
void print_boot_timing() noexcept;

// --- board interrupts ----------------------------------------------------------------------
// A device's wired interrupt (its device tree specifier) raises sink line `line` (0 to
// 63, below msi lines in use) through the board's controller: on the BCM2836/BCM2835 pair
// the line is masked when it fires, and `rearm_irq` unmasks it once the driver has
// serviced the device (a level-triggered line would otherwise fire again at once). False
// for a controller or specifier this platform does not route yet (GIC SPIs: open item).
bool bind_irq(const devicetree::blob::specifier& s, unsigned line) noexcept;
void rearm_irq(unsigned line) noexcept;

// --- entropy -------------------------------------------------------------------------------
// FEAT_RNG where the cores have it (RNDRRS, RNDR), else the SoC's RNG the tree names (the
// BCM2835 RNG), with random::hardware_source's health checks; without either, fill fails.
struct board_entropy {
  bool fill(std::span<std::byte> out) noexcept;
};
static_assert(random::entropy_source<board_entropy>);
// Which source board_entropy uses: "FEAT_RNG", "bcm2835-rng" or "none".
const char* entropy_name() noexcept;

// --- end of run ----------------------------------------------------------------------------
// Signals the result to a QEMU test harness (semihosting exit status 33 for 0, 35
// otherwise; skipped without semihosting), then powers off: PSCI SYSTEM_OFF, or the
// BCM2835 PM block's halt; spins in WFI if neither works.
[[noreturn]] void finish(int status) noexcept;
// Resets the board through the BCM2835 PM watchdog or PSCI SYSTEM_RESET; returns if
// neither is present.
void reset() noexcept;
int app_main() noexcept;

// --- the arch-neutral names (decision 0036) ------------------------------------------------
using clock = counter_clock;
using entropy = board_entropy;
using interrupt_lines = gic_lines;
using mmio = device_mmio;
using config_access = pci::ecam_access;
config_access pci_config() noexcept;
inline const pci::host_bridge& pci_bridge() noexcept { return info().pci_bridge; }
inline void disable_interrupts() noexcept { cpu::irq_disable(); }

} // namespace vtr::platform
