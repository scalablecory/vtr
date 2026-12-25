// The AArch64 kernel-image platform (decision 0050): the composition root for no-OS
// images that a board's firmware enters the way it enters a Linux kernel (the arm64
// `Image` header, the device tree's address in x0): the Raspberry Pi firmware's
// kernel8.img, and QEMU's -kernel on raspi3b, raspi4b, virt and xlnx-zcu102. It reads
// the CPU's exception level and drops from EL2 to EL1, relocates itself, reads the device
// tree (board.hpp: every address from it), sets up the machine (hal/aarch64: vectors,
// identity page tables, the generic timer; a GICv2, or the BCM2836 per-core controller
// with the BCM2835 one chained to it), the console (PL011, BCM2835 mini UART or Cadence
// UART) and the memory the tree names, then calls the application's
// `vtr::platform::app_main` on the boot core; `start_cores` starts the others by the
// tree's enable-method (spin table or PSCI; decision 0059).
//
// The arch-neutral names at the end are decision 0036's, as on aarch64-uefi.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/aarch64/aarch64.hpp>
#include <vtr/allocators/paging.hpp>
#include <vtr/allocators/provider.hpp>
#include <vtr/devicetree/devicetree.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/pci/topology.hpp>
#include <vtr/platform/board.hpp>

namespace vtr::platform {

// --- the machine (hal/aarch64) --------------------------------------------------------------
namespace cpu = aarch64::cpu;
using aarch64::console_try_again;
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
// unmapped, and the firmware's spin tables are there), identity mapped, in chunks as on
// x86_64-uefi (the system pages grow from it; anything smaller than a chunk comes from
// alloc::pages).
inline constexpr std::size_t memory_regions_max = 16;
using memory_provider = alloc::region_provider<memory_regions_max>;
memory_provider& memory() noexcept;
// The page sizes that map memory(), for alloc::mapped_provider, as on aarch64-uefi.
inline constexpr alloc::page_size_set mapped_page_sizes{4096, alloc::huge_page_2m};
struct frame_counters {
  std::size_t allocations = 0, fallbacks = 0, in_use = 0, largest = 0;
};
frame_counters default_frames() noexcept;

// --- cores (decision 0037; src/smp.cpp, linked only into images that start cores) ----------
// The boot core and the seven a GICv2 can route to.
inline constexpr unsigned max_cores = 1 + aarch64::max_started_cores;
// The device tree's cpu nodes this platform can start (enable-method "psci" with PSCI in
// the tree, or "spin-table" with a cpu-release-addr), the boot core included, at most
// max_cores.
unsigned cores() noexcept;
// This core's index: 0 for the boot core, 1 to n - 1 for the cores start_cores started.
using aarch64::this_core;
// The firmware's id of this core (MPIDR_EL1's affinity fields).
inline std::uint64_t this_core_id() noexcept { return aarch64::this_mpidr(); }
using aarch64::interrupt_counts;
using aarch64::interrupts_taken;
using core_main = void (*)(unsigned core) noexcept;
// As on aarch64-uefi: starts up to n - 1 more cores running main(core), by PSCI or the
// spin table as each cpu node says, memory from memory(), once, from the boot core.
// Returns the cores running, the boot core included. On the BCM2836 controller (raspi3b)
// the BCM2835's interrupts (bind_irq) stay on the boot core.
unsigned start_cores(unsigned n, core_main main) noexcept;
// Raises `line` on core `core` from any core (the cross-core doorbell: an SGI on a GIC,
// a BCM2836 mailbox on raspi3b).
using aarch64::interrupt_core;

// --- boot information ----------------------------------------------------------------------
struct boot_info {
  std::uint64_t dtb = 0, dtb_size = 0; // the tree the firmware passed in x0
  unsigned entry_el = 0;               // the exception level the firmware entered at
  std::uint64_t image_start = 0, image_end = 0;
  std::uint64_t memory_bytes = 0; // in memory() at boot
  board::description board{};
  std::uint64_t counter_entry = 0, counter_ready = 0;
};
const boot_info& info() noexcept;
// The device tree, parsed (valid for the whole run: the tree's memory is not reused).
const devicetree::blob& tree() noexcept;
void print_boot_timing() noexcept;

// --- board interrupts ----------------------------------------------------------------------
// A device's wired interrupt (its device tree specifier) raises sink line `line` (0 to
// 63, below the msi lines in use) of the calling core through the board's controller:
// a GIC SPI (`<0 n flags>`, rising edge or high level; aarch64::bind_spi), or a BCM2835
// line (`<bank irq>`, delivered on the boot core). A level-triggered line is masked when
// it fires, because it would otherwise fire again at once, and unmasked by `rearm_irq`; an
// edge line stays unmasked.

// Unmasks `line` once the driver has serviced the device. An interrupt_source's wait calls
// this; a program that serves its device without one calls it itself.
void rearm_irq(unsigned line) noexcept;
// How a wait opens a line here.
struct irq_gate {
  static void open(unsigned line) noexcept { rearm_irq(line); }
};
// The source for wired interrupts: its wait opens the line (decision 0237). A program with
// MSIs and software lines alone can take exec::interrupt_source.
using interrupt_source = exec::basic_interrupt_source<irq_gate>;
namespace detail {
bool bind_line(const devicetree::blob::specifier& s, unsigned line) noexcept;
}
// Takes the source that is, or will be, this core's sink: the tree says whether the line is
// level-triggered, so one that never opens a line does not compile. `Gate` is irq_gate, or
// one of the program's over rearm_irq. False for a controller or specifier this platform does
// not route (a PPI, a falling edge or low level, another controller's specifier), or a line
// bound already.
template <class Gate>
  requires(!std::same_as<Gate, exec::no_gate>)
bool bind_irq(exec::basic_interrupt_source<Gate>&, const devicetree::blob::specifier& s,
              unsigned line) noexcept {
  return detail::bind_line(s, line);
}

// --- PCI Express (src/pci.cpp: linked only into images that use it; decision 0090) --------
// The tree's pci-host-ecam-generic host bridge (QEMU's virt). Its description, read from
// the tree on first use (nothing without one).
const std::optional<board::pci_host>& pci_host() noexcept;
// ECAM over it, mapped on first use: the boot core's, before start_cores (it changes the
// page tables). An accessor over no buses (everything reads absent) without a host.
pci::ecam_access pci_config() noexcept;
// Its windows (decision 0039: BAR bus addresses to CPU addresses), and its buses and
// windows as what pci::assign hands out.
const pci::host_bridge& pci_bridge() noexcept;
pci::resources pci_resources() noexcept;
// A function's INTx (pci::topology_view::intx) through the host's interrupt-map to a GIC
// SPI, raising `sink`'s line `line` as bind_irq does. INTx is level-triggered. False without
// a host, a map entry or a controller bind_irq takes.
bool pci_bind_intx(interrupt_source& sink, const pci::intx_route& r, unsigned line) noexcept;
// The DMA domain of every function below the host (no IOMMU: they share it): bus
// addresses are physical and coherent, as QEMU's virt describes its host (dma-coherent,
// no iommu-map, no dma-ranges). Nothing when the tree says otherwise: a function's DMA
// would then go through a translation or need cache maintenance this domain does not do.
std::optional<identity_dma> pci_dma() noexcept;

// --- entropy -------------------------------------------------------------------------------
// FEAT_RNG where the cores have it (RNDRRS, RNDR), else the SoC's RNG the tree names (the
// BCM2835 RNG), with random::hardware_source's health checks, else the firmware's seed in
// /chosen/rng-seed (at least 32 bytes; folded into a key, wiped from the tree, expanded by
// SipHash in counter mode: decision 0066); without any, fill fails.
struct board_entropy {
  bool fill(std::span<std::byte> out) noexcept;
};
static_assert(random::entropy_source<board_entropy>);
// Which source board_entropy uses: "FEAT_RNG", "bcm2835-rng", "rng-seed" or "none".
const char* entropy_name() noexcept;

// --- where the program is --------------------------------------------------------------------
// Prints the calls that lead here (platforms/x86_64-uefi's platform.hpp has the contract).
// After interrupted code it prints that the next lines can be wrong: on 64-bit Arm the
// compiler does not describe the stack in a function's first and last instructions.
void print_trace() noexcept;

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
inline void disable_interrupts() noexcept { cpu::irq_disable(); }

} // namespace vtr::platform
