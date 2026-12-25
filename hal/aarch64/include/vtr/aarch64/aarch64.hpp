// The AArch64 machine backend (decisions 0025, 0036): EL1 setup (exception vectors, the
// MMU with identity page tables), the GICv2 interrupt controller with GICv2m MSI frames,
// the generic timer's virtual counter and timer, FEAT_RNG entropy, the PL011 console,
// PSCI power control, MMIO mappings and PCI configuration through ECAM. It runs on one
// core at EL1, after the firmware has handed the machine over; a composition root
// (platforms/aarch64-uefi) reads the device tree and calls setup with what it found.
#pragma once

#include <concepts>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vtr/aarch64/cpu.hpp>
#include <vtr/arm/gicv2.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/random/hardware.hpp>
#include <vtr/time/time.hpp>

namespace vtr::aarch64 {

namespace gic = arm::gic; // hal/arm's GICv2 driver

// --- what the firmware's description gives the machine ------------------------------------
struct machine_description {
  std::uint64_t uart = 0;           // PL011 registers (0: another console, or none)
  std::uint64_t gicd = 0, gicc = 0; // GICv2 distributor and CPU interface
  std::uint64_t v2m = 0;            // GICv2m MSI frame (0: none, no MSIs)
  unsigned timer_ppi = 27;          // the virtual timer's interrupt ID (PPI 11 + 16)
  bool psci_hvc = true;             // PSCI conduit: HVC, else SMC
  bool psci = false;                // PSCI present
  // A machine without a GIC (the BCM2836 per-core controller of raspi3b) takes its own
  // interrupts: setup leaves the GIC alone and an IRQ calls `irq`, which reports through
  // timer_interrupt, device_interrupt and doorbell_interrupt. `core_init` runs on each
  // core start_cores starts (with its MPIDR), before its interrupts are unmasked: it
  // routes that core's timer and doorbell to it. `wake` raises the doorbell interrupt on
  // the core with that MPIDR (this one included). All null with a GIC.
  void (*irq)() noexcept = nullptr;
  void (*core_init)(std::uint64_t mpidr) noexcept = nullptr;
  void (*wake)(std::uint64_t mpidr) noexcept = nullptr;
};

// For a machine_description::irq handler: the virtual timer fired (masked until the next
// idle wait arms it, and counted), and line `line` of this core's interrupt sink was
// raised (counted; a line past 63 is counted as foreign), and this core's doorbell rang
// (the lines interrupt_core raised are moved to its sink; counted as a device interrupt).
void timer_interrupt() noexcept;
void device_interrupt(unsigned line) noexcept;
void doorbell_interrupt() noexcept;
// An interrupt the handler did not recognize, counted as foreign; a spurious entry.
void foreign_interrupt() noexcept;
void spurious_interrupt() noexcept;

// --- serial console -------------------------------------------------------------------------
// Until console_init, output goes nowhere. write and print wait for the UART, and lose
// nothing on one that sends at 9,600 baud or more. One that takes nothing (held by flow
// control, or without its clock) costs the first of them 100 ms; each one after that looks
// at it once and drops its text, until a look finds room. Then a line says how many
// characters were lost (machine::serial_line).
//
// A board's UART that is no PL011 (the BCM2835 mini UART, the Cadence UART): whether it
// takes a character now, and the write of one after room said yes. Neither waits.
struct board_console {
  bool (*room)() noexcept = nullptr;
  void (*send)(char) noexcept = nullptr;
};
void console_init(std::uint64_t pl011) noexcept;
void console_init(board_console console) noexcept; // with both functions
// For a panic, before its report: a console that takes nothing is waited for once more, as
// long as the first time. No wait otherwise.
void console_try_again() noexcept;
void write(const char* s, std::size_t n) noexcept;
void write(const char* s) noexcept;
// printf subset (vtr/core/printf.hpp).
void print(const char* fmt, ...) noexcept __attribute__((format(printf, 1, 2)));
void vprint(const char* fmt, va_list ap) noexcept;
std::size_t format(char* out, std::size_t n, const char* fmt, ...) noexcept
    __attribute__((format(printf, 3, 4)));
std::size_t vformat(char* out, std::size_t n, const char* fmt, va_list ap) noexcept;
// For a writer that must not wait for the UART (the UEFI web host's paced log console): writes the
// first of the `size` bytes at `text` that the UART's transmit FIFO has room for now, as they are
// (no newline translation: the caller sends "\r\n"), and returns how many; 0 while it is full, all
// of them without a console. A caller that finds it full waits `serial_fifo_drain` before it asks
// again. Until the line ends ("\n"), it is open: write and print end it first with a newline, so
// their text starts on a line of its own and the writer finds its line cut (paced_line_unfinished
// false).
std::size_t write_some(const char* text, std::size_t size) noexcept;
// True while a line write_some began has not ended (the comment above).
bool paced_line_unfinished() noexcept;
// The time a transmit FIFO of 16 bytes (the PL011 before r1p5; r1p5's has 32) takes to
// empty at 115,200 baud, ten bits a byte (8N1). The firmware chose the rate: at a faster
// one a paced writer asks again late, at a slower one early, and finds it still full.
inline constexpr time::duration serial_fifo_drain =
    time::microseconds(16 * 10 * 1'000'000 / 115'200);
struct serial_console {
  void write(std::string_view s) noexcept { aarch64::write(s.data(), s.size()); }
  // write_some and paced_line_unfinished, for a paced writer (the comments above).
  static std::size_t write_some(std::string_view text) noexcept {
    return aarch64::write_some(text.data(), text.size());
  }
  static bool line_unfinished() noexcept { return paced_line_unfinished(); }
  static constexpr time::duration fifo_drain = serial_fifo_drain;
};
static_assert(machine::console<serial_console>);

// --- time ----------------------------------------------------------------------------------
// The generic timer's virtual counter (CNTVCT_EL0, CNTFRQ_EL0 ticks a second). Instant 0 is
// count 0 (power-on under QEMU and KVM).
struct counter_clock {
  [[nodiscard]] time::instant now() const noexcept;
};
static_assert(time::clock<counter_clock>);
std::uint64_t counter_hz() noexcept;
std::uint64_t counter_to_ns(std::uint64_t ticks) noexcept;
// Reads CNTFRQ_EL0 (the firmware sets it); panics outside 1 kHz to 10 GHz.
void init_counter() noexcept;

// --- entropy -------------------------------------------------------------------------------
// FEAT_RNG: RNDRRS as the seed instruction (reseeded before each read), RNDR as the
// DRBG; the health checks are random::hardware_source's (decision 0021). Without
// FEAT_RNG fill() fails and compositions stop (QEMU: `-cpu max` has it; cortex-a76 does
// not).
struct arm_rng {
  static bool has_seed() noexcept { return cpu::has_rndr(); }
  static bool has_rand() noexcept { return cpu::has_rndr(); }
  static bool seed(std::uint64_t& v) noexcept { return cpu::rndrrs(v); }
  static bool rand(std::uint64_t& v) noexcept { return cpu::rndr(v); }
  static void pause() noexcept { asm volatile("yield"); }
};
using cpu_entropy = random::hardware_source<arm_rng>;
static_assert(random::entropy_source<cpu_entropy>);

// --- machine setup -------------------------------------------------------------------------
struct image_layout {
  std::uint64_t text_start = 0, rodata_start = 0, data_start = 0, end = 0;
};
// Before setup, for each RAM region of the firmware's memory map (every type that is
// memory, the firmware's own included: the image still runs on its stack): maps it
// normal write-back, read-write, no-execute. False past max_mapped_ram or when the page
// table pool runs out (the caller panics).
bool map_ram(std::uint64_t start, std::uint64_t pages) noexcept;
// After ExitBootServices, with interrupts masked: installs the exception vectors, maps the
// image's text read-execute and its rodata read-only (the rest stays read-write,
// no-execute), unmaps the main stack's guard page, maps the description's device
// registers, and switches to these identity tables (4 KiB granule, 48-bit addresses;
// anything not mapped faults, address 0 included). Then initializes the GIC (every SPI
// masked), the virtual timer (masked) and the v2m frame's lines. Panics if the
// description lacks the GIC, the CPU lacks the 4 KiB granule, or the counter frequency is
// out of range.
void setup(const machine_description& m, const image_layout& image) noexcept;
// Addresses the page tables can map: below 2^48, and RAM below 512 GiB.
inline constexpr std::uint64_t max_mapped_ram = std::uint64_t{512} << 30;
// Leaves the firmware's stack: from here the image runs at EL1 on SP_EL0 (the main stack,
// main_stack_bytes, with an unmapped guard page below it) and takes exceptions on SP_EL1
// (a 16 KiB stack of their own). Calls fn(arg), which must not return.
[[noreturn]] void run_on_main_stack(void (*fn)(void*), void* arg) noexcept;

// --- stacks --------------------------------------------------------------------------------
inline constexpr std::size_t main_stack_bytes = 256 * 1024;
inline constexpr std::size_t exception_stack_bytes = 16 * 1024;

// --- cores (decision 0037) -----------------------------------------------------------------
// This core's index (0 for the boot core; a started core's from start_cores) and its
// MPIDR_EL1 affinity fields (Aff3 to Aff0, as the device tree's cpu nodes name them).
unsigned this_core() noexcept;
std::uint64_t this_mpidr() noexcept;
// GICv2 routes an SPI to at most eight CPU interfaces.
inline constexpr unsigned max_started_cores = 7;
// Memory a started core needs from the caller: its main and exception stacks and its
// state. The stacks are mapped again in a window of their own (stack_window), each with an
// unmapped guard page below it: adding those mappings changes no live translation, where
// unmapping a page of the identity map would split a live block without the
// break-before-make the architecture requires.
inline constexpr std::size_t core_memory_bytes = main_stack_bytes + exception_stack_bytes + 4096;
inline constexpr std::uint64_t stack_window = std::uint64_t{0xff} << 40;
struct core_spec {
  std::uint64_t mpidr = 0;
  std::byte* memory = nullptr; // core_memory_bytes, 4 KiB aligned, identity mapped RAM
  // The device tree's cpu-release-addr when the core's enable-method is "spin-table"
  // (the Raspberry Pi firmware's, and QEMU's raspi machines'); 0 for PSCI.
  std::uint64_t release = 0;
};
using core_entry = void (*)(unsigned index, void* arg) noexcept;
// Starts the cores in `cores` (at most max_started_cores) on the boot core, once
// (smp.cpp: linked only into images that call it): by PSCI CPU_ON, or for a core with a
// release address by the spin table (Linux's arm64 booting protocol: the entry's physical
// address is written there, cleaned to the point of coherency, and an SEV wakes the
// core; it may enter at EL2, and is brought to EL1 as the boot core was). The v2m SPIs
// are shared out: with n = count + 1 cores, each index i owns lines() = total / n of
// them, from base + i * lines() (the boot core keeps the first share, so its drivers must
// use lines below it), each routed to its own core. A started core takes the next index
// (1, 2, ...), enables its MMU on the boot core's tables, its FP/SIMD unit, exception
// vectors, GIC CPU interface (or the board's core_init) and timer, and runs
// `entry(index, arg)` with interrupts enabled on its own stacks; if entry returns the
// core waits for interrupts with them masked. A core PSCI refuses is skipped (without
// PSCI, every PSCI core is); one turned on or released that has not reached its entry
// within 2 s panics (nothing can stop it, and it may yet run on the memory and
// interrupts it was given). Returns the number started.
unsigned start_cores(const core_spec* cores, unsigned count, core_entry entry, void* arg) noexcept;
// Raises interrupt line `line` (0 to 63) on core `core`, from any core, this one
// included: the cross-core doorbell (M3 review M3A-6). The line's bit goes into that
// core's doorbell word, and SGI doorbell_sgi (or the board's wake) interrupts it; its
// handler moves the bits to the core's interrupt sink (kept until it has one). Stores
// before the call are visible to that core when it takes the interrupt. Reaches the
// started cores once start_cores has returned; false for a core not running or a line
// past 63.
bool interrupt_core(unsigned core, unsigned line) noexcept;
inline constexpr std::uint32_t doorbell_sgi = 0;

// --- interrupts ----------------------------------------------------------------------------
// Line L of the interrupt sink is v2m SPI base + L (edge-triggered, routed to this core).
inline constexpr unsigned msi_lines = 64;
void set_interrupt_sink(exec::interrupt_sink* sink) noexcept;
using msi_message = machine::msi_message;
// The message that raises `line`: a write of the SPI number to the v2m frame's
// MSI_SETSPI_NS. {0, 0} without a v2m frame or for a line past what the frame offers.
msi_message msi_for_line(unsigned line) noexcept;
struct gic_lines {
  [[nodiscard]] unsigned lines() const noexcept;
  [[nodiscard]] msi_message message_for(unsigned line) const noexcept { return msi_for_line(line); }
  void set_sink(exec::interrupt_sink* s) noexcept { set_interrupt_sink(s); }
};
static_assert(machine::interrupt_lines<gic_lines, exec::interrupt_source>);
// Raises `line` on this core: for a line in this core's v2m share, through the
// distributor (GICD_SGIR cannot target an SPI; this sets the SPI pending, GICD_ISPENDR),
// the same path a device MSI takes after the frame; otherwise (no v2m frame: raspi4b,
// xlnx-zcu102, raspi3b) through this core's doorbell, as interrupt_core does.
void self_interrupt(unsigned line) noexcept;
// Interrupts this core has taken. The sink, lines, messages and idle wait here are this
// core's too: each core sets its own sink.
// `foreign`: interrupts no one on this core claimed (SPIs outside its share, unbound
// wired lines), ended with no effect (gic::taken).
using interrupt_counts = gic::taken;
interrupt_counts interrupts_taken() noexcept;

// Wired interrupts on the GIC: SPI `id` (32 up, not a v2m line) raises line `line` (0 to
// 63) of the calling core's interrupt sink; it is configured edge-triggered (bind_spi) or
// level-sensitive (bind_level_spi), routed to this core and enabled. An edge SPI stays
// enabled. A level-sensitive one is disabled when it is taken (the device holds it asserted
// until its driver services it, which would otherwise interrupt again at once) and enabled
// again by rearm_spi. At most max_wired bindings, made once each; false without a GIC, for an
// ID out of range, a v2m line, an ID already bound, a line past 63 or a full table.
inline constexpr unsigned max_wired = 32;
bool bind_spi(std::uint32_t id, unsigned line) noexcept;
namespace detail {
bool bind_wired(std::uint32_t id, unsigned line, bool edge) noexcept;
} // namespace detail
// Enables again the level-sensitive SPIs bound to `line` on this core. An
// interrupt_source's wait calls this; a program that serves its device without one calls it
// itself.
void rearm_spi(unsigned line) noexcept;
// How a wait opens a line here.
struct spi_gate {
  static void open(unsigned line) noexcept { rearm_spi(line); }
};
// The source for a program with level-sensitive SPIs: its wait opens the line (decision
// 0237). One with MSIs and edge SPIs alone takes exec::interrupt_source.
using interrupt_source = exec::basic_interrupt_source<spi_gate>;
// Takes the source whose lines the SPI is one of, so that one that never opens a line does
// not compile: `interrupt_source`, or a platform's with a gate over rearm_spi.
template <class Gate>
  requires(!std::same_as<Gate, exec::no_gate>)
bool bind_level_spi(exec::basic_interrupt_source<Gate>&, std::uint32_t id, unsigned line) noexcept {
  return detail::bind_wired(id, line, /*edge=*/false);
}
// Either kind, for a platform that takes the program's source itself, with a gate that opens a
// level-sensitive line (bind_irq of aarch64-kernel).
inline bool bind_checked_spi(std::uint32_t id, unsigned line, bool edge) noexcept {
  return detail::bind_wired(id, line, edge);
}

// The blocking event source for the run loop: arms the virtual timer at the deadline and
// waits for an interrupt (WFI). Returns at once if a device line is already pending.
class idle_source {
public:
  bool poll() noexcept { return false; }
  void wait(time::instant deadline) noexcept;
};
static_assert(io::blocking_event_source<idle_source>);

// --- memory and devices --------------------------------------------------------------------
// Ensures [phys, phys+size) is mapped as device memory (nGnRE, no-execute) and returns its
// identity address; nullptr for a range overlapping RAM (mapping it twice with different
// attributes is not allowed) or past what the page tables cover.
volatile void* map_mmio(phys_addr phys, std::uint64_t size) noexcept;
// Maps [phys, phys+size) Normal Non-cacheable (Arm's write-combining: stores gather, no
// line is cached, so a scanning device sees them without cache maintenance), cleans and
// invalidates the lines the range has in the caches from another mapping (the firmware's
// write-back one: clean_invalidate_dcache), and returns its identity address; nullptr, as
// map_mmio, for a range mapped otherwise already (RAM) or past the page tables. For a
// framebuffer.
volatile void* map_write_combining(phys_addr phys, std::uint64_t size) noexcept;
// Whether the page mapping `addr` is present and Normal Non-cacheable: for tests.
bool page_non_cacheable(std::uint64_t addr) noexcept;
struct device_mmio {
  volatile void* operator()(phys_addr phys, std::uint64_t size) const noexcept {
    return map_mmio(phys, size);
  }
};
static_assert(machine::mmio_mapper<device_mmio>);

// Data cache maintenance by virtual address over [p, p + n), to the point of coherency,
// line by line (the line size from CTR_EL0), then DSB SY: `clean_dcache` writes dirty
// lines back (DC CVAC), `clean_invalidate_dcache` writes back and drops them (DC CIVAC:
// a plain invalidate could discard a dirty line's other bytes, outside the range).
void clean_dcache(const void* p, std::size_t n) noexcept;
void clean_invalidate_dcache(const void* p, std::size_t n) noexcept;

// Memory as devices see it here (decision 0039): virtual is physical (the identity map).
// `identity_memory` is coherent DMA, true for QEMU's virtio devices (decision 0036);
// `noncoherent_memory` does the cache maintenance a non-coherent device needs.
struct identity_memory {
  static constexpr bool coherent = true;
  static phys_addr phys_of(const void* p) noexcept {
    return phys_addr{reinterpret_cast<std::uintptr_t>(p)};
  }
  static void clean(std::span<const std::byte>) noexcept {}
  static void invalidate(std::span<const std::byte>) noexcept {}
};
struct noncoherent_memory {
  static constexpr bool coherent = false;
  static phys_addr phys_of(const void* p) noexcept { return identity_memory::phys_of(p); }
  static void clean(std::span<const std::byte> s) noexcept { clean_dcache(s.data(), s.size()); }
  static void invalidate(std::span<const std::byte> s) noexcept {
    clean_invalidate_dcache(s.data(), s.size());
  }
};
// Only addresses below stack_window are identity mapped: a started core's stacks are
// mapped again above it, where a pointer is not a physical address, so a buffer there is
// refused as unaddressable rather than given to a device (M3 review M3A-9).
inline constexpr machine::linear_dma_domain<identity_memory>::window identity_window{
    phys_addr{0}, dma_addr{0}, stack_window};
struct identity_dma : machine::linear_dma_domain<identity_memory> {
  constexpr identity_dma() noexcept : linear_dma_domain(identity_window) {}
};
struct noncoherent_dma : machine::linear_dma_domain<noncoherent_memory> {
  constexpr noncoherent_dma() noexcept : linear_dma_domain(identity_window) {}
};
static_assert(machine::dma_domain<identity_dma>);
static_assert(machine::dma_domain<noncoherent_dma>);

// --- power ---------------------------------------------------------------------------------
// PSCI SYSTEM_OFF (0x84000008) through the conduit the description named; returns only
// if PSCI is absent or refused.
void system_off() noexcept;
// PSCI SYSTEM_RESET (0x84000009), the same way; returns only if PSCI is absent or refused.
void system_reset() noexcept;
// Arm semihosting SYS_EXIT_EXTENDED with `status` as the exit code (QEMU with
// -semihosting exits with it). Without semihosting the HLT traps; the trap is caught and
// this returns.
void semihosting_exit(std::uint32_t status) noexcept;

// --- diagnostics ---------------------------------------------------------------------------
// The exception taken, for fatal_exception and the tests.
struct exception_frame {
  std::uint64_t x[31];
  std::uint64_t sp, elr, spsr, esr, far;
};

} // namespace vtr::aarch64
