// The x86-64 machine backend (decision 0025): CPU setup (GDT, IDT, TSS, identity paging),
// the x2APIC with the TSC-deadline timer and MSI delivery, the TSC clock, RDSEED/RDRAND
// entropy, the COM1 serial console, MMIO mappings and PCI configuration through ports,
// and starting the other cores (start_cores, decision 0037). It runs on the boot core
// after the firmware has handed the machine over; a composition root
// (platforms/x86_64-uefi) calls setup_cpu and supplies what this needs from the boot.
#pragma once

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/random/hardware.hpp>
#include <vtr/time/time.hpp>
#include <vtr/x86_64/cpu.hpp>
#include <vtr/x86_64/vectors.hpp>

namespace vtr::x86_64 {

// --- serial console (COM1) -------------------------------------------------------------
// write and print wait for the UART, and lose nothing on one that sends. Where the far end
// takes nothing (a virtual machine's console on a pipe nobody reads), the first of them waits
// 50 to 300 ms, and gives its text up; each one after that looks at the port once and drops
// its text, until a look finds room. Then a line says how many characters were lost
// (machine::serial_line).
void console_init() noexcept;
void write(const char* s, std::size_t n) noexcept;
void write(const char* s) noexcept;
// printf subset: %d %i %u %x %X %s %c %p %%, with flags '0' '-', width, and the lengths
// hh h l ll z j t.
void print(const char* fmt, ...) noexcept __attribute__((format(printf, 1, 2)));
void vprint(const char* fmt, va_list ap) noexcept;
std::size_t format(char* out, std::size_t n, const char* fmt, ...) noexcept
    __attribute__((format(printf, 3, 4)));
std::size_t vformat(char* out, std::size_t n, const char* fmt, va_list ap) noexcept;
// For a writer that must not wait for the UART (the UEFI web host's paced log console): writes the
// first of the `size` bytes at `text` that the transmit FIFO takes now, as they are (no newline
// translation: the caller sends "\r\n"), and returns how many; 0 while the FIFO is not empty. It
// fills the FIFO only when it is empty (LSR.THRE), 16 bytes on a 16550A, so a caller that finds 0
// waits `serial_fifo_drain` before it asks again. Until the line ends ("\n"), it is open: write and
// print end it first with a newline, so their text starts on a line of its own and the writer finds
// its line cut (paced_line_unfinished false).
std::size_t write_some(const char* text, std::size_t size) noexcept;
// For a panic, before its report: a console that takes nothing is waited for once more, as
// long as the first time. No wait otherwise.
void console_try_again() noexcept;
// True while a line write_some began has not ended (the comment above).
bool paced_line_unfinished() noexcept;
// The time a full transmit FIFO takes to empty: 16 bytes at the console's 115,200 baud, ten
// bits each (8N1).
inline constexpr time::duration serial_fifo_drain =
    time::microseconds(16 * 10 * 1'000'000 / 115'200);
// The serial console as a machine::console.
struct serial_console {
  void write(std::string_view s) noexcept { x86_64::write(s.data(), s.size()); }
  // write_some and paced_line_unfinished, for a paced writer (the comments above).
  static std::size_t write_some(std::string_view text) noexcept {
    return x86_64::write_some(text.data(), text.size());
  }
  static bool line_unfinished() noexcept { return paced_line_unfinished(); }
  static constexpr time::duration fifo_drain = serial_fifo_drain;
};
static_assert(machine::console<serial_console>);

// --- time ----------------------------------------------------------------------------------
// Invariant TSC. Instant 0 is TSC 0 (VM power-on). Reads before set_tsc_frequency are 0.
struct tsc_clock {
  [[nodiscard]] time::instant now() const noexcept;
};
static_assert(time::clock<tsc_clock>);
std::uint64_t tsc_hz() noexcept;
// Once, before anything reads the clock: another frequency later rescales every tick since
// instant 0, so tsc_clock jumps, back as well as forward. Not checked.
void set_tsc_frequency(std::uint64_t hz) noexcept;
std::uint64_t tsc_to_ns(std::uint64_t ticks) noexcept;
// The TSC frequency the CPU (CPUID leaf 0x15), KVM's paravirtual clock or Hyper-V's
// frequency register reports, the first that does; 0 if none does.
std::uint64_t reported_tsc_hz() noexcept;
// KVM's feature bits (KVM_FEATURE_*: EAX of its second CPUID leaf), wherever its leaves are
// (hypervisor.hpp); 0 when not under KVM.
std::uint32_t kvm_features() noexcept;
// The TSC frequency timed against `stall_us(10'000)` (a firmware delay of that many
// microseconds, true if it waited), the shortest of three runs; a run whose stall failed
// is not counted. 0 if none succeeded or the result is outside 1 MHz to 100 GHz (the
// caller panics rather than run every timer on a garbage rate).
template <class Stall>
std::uint64_t time_tsc(Stall&& stall_us) noexcept {
  std::uint64_t best = ~0ull;
  for (int i = 0; i < 3; ++i) {
    const std::uint64_t t0 = cpu::rdtsc();
    const bool waited = stall_us(std::uint64_t{10'000});
    const std::uint64_t d = cpu::rdtsc() - t0;
    if (waited && d < best)
      best = d;
  }
  return best >= 10'000 && best <= 1'000'000'000 ? best * 100 : 0;
}
// The TSC frequency: reported_tsc_hz(), or else time_tsc(stall_us).
template <class Stall>
std::uint64_t calibrate_tsc(Stall&& stall_us) noexcept {
  if (const std::uint64_t hz = reported_tsc_hz())
    return hz;
  return time_tsc(stall_us);
}

// --- entropy -------------------------------------------------------------------------------
// The bare-metal entropy source: RDSEED (a conditioned entropy source, NIST SP 800-90B/C),
// falling back to RDRAND (a DRBG reseeded from it) when RDSEED is absent or exhausted.
// Health checks per 64-bit word: bounded retries (RDSEED 128, RDRAND 10, as Intel
// recommends), a repetition-count test against the previous word, and rejection of the
// all-zero and all-ones words some broken parts return with the carry flag set. fill()
// returns false if no instruction exists or a check keeps failing; compositions treat that
// as fatal at start-up. The policy is random::hardware_source (tested on the host with a
// scripted fake); this supplies the instructions. Decision 0021. The instructions are
// unprivileged, so this part also runs in a host process (x86_64_entropy_test).
struct x86_rng {
  static bool has_seed() noexcept; // CPUID.7.EBX[18]
  static bool has_rand() noexcept; // CPUID.1.ECX[30]
  static bool seed(std::uint64_t& v) noexcept;
  static bool rand(std::uint64_t& v) noexcept;
  static void pause() noexcept;
};
using cpu_entropy = random::hardware_source<x86_rng>;
static_assert(random::entropy_source<cpu_entropy>);

// --- machine setup -------------------------------------------------------------------------
// The image's sections, from its linker script: text runs read-execute, rodata read-only,
// everything from data on read-write and no-execute.
struct image_layout {
  std::uint64_t text_start = 0, rodata_start = 0, data_start = 0;
};
// After ExitBootServices, with interrupts off: loads the GDT, TSS and IDT, builds identity
// page tables for the low 4 GiB and RAM up to `ram_end` (3 to 4 GiB uncached, but for what
// map_ram is told of), maps the image's pages by `image`, unmaps the null page and the stack
// guard, and enables the x2APIC. Panics if the CPU lacks 1 GiB pages, no-execute pages, the
// x2APIC or the TSC-deadline timer. RAM above max_mapped_ram is not mapped: the caller gives
// no memory above it out (select_conventional's ceiling).
void setup_cpu(std::uint64_t ram_end, const image_layout& image) noexcept;
// The RAM the page tables can map: 8 TiB (16 of the 32 page-directory-pointer tables in
// the pool; the rest are for 4 KiB splits and MMIO).
inline constexpr std::uint64_t max_mapped_ram = std::uint64_t{8} << 40;
// Says that [start, start + pages * 4 KiB) is RAM: the part from 3 to 4 GiB becomes write-back.
// A PC has its devices there, and may have RAM beside them; RAM that nobody names here works,
// some fifty to a hundred times slower. After setup_cpu, before other cores start, for each RAM
// range of a memory map that was validated. Each 2 MiB page that a range covers only in part takes
// a table from the pool while half of it is free, so join neighbours first (hal/uefi's
// each_ram_range); after that the RAM in such pages stays uncached. Returns how many pages of the
// range do.
std::uint64_t map_ram(std::uint64_t start, std::uint64_t pages) noexcept;
// Lets [start, start + pages * 4 KiB) execute (firmware runtime-services code). The range
// must be mapped (map_firmware).
void allow_execute(std::uint64_t start, std::uint64_t pages) noexcept;
// Maps the GiBs holding [start, start + pages * 4 KiB) write-back, no-execute, where not
// mapped already: firmware ranges the image uses after boot (runtime services, ACPI
// tables) may lie above both RAM and 4 GiB. False, mapping nothing, for a range past
// what the page tables cover (128 TiB) or one whose tables the pool cannot hold.
bool map_firmware(std::uint64_t start, std::uint64_t pages) noexcept;

// --- cores (decision 0037) -----------------------------------------------------------------
// This core's index (0 for the boot core; a started core's from start_cores) and APIC id.
unsigned this_core() noexcept;
std::uint32_t this_apic_id() noexcept;
// Memory a started core needs from the caller: its stack with an unmapped guard page below
// it (main_stack_bytes), three 16 KiB exception stacks, its GDT, TSS and per-core block.
inline constexpr std::size_t core_memory_bytes = 4096 + (256 + 48 + 4) * 1024;
struct core_spec {
  std::uint32_t apic_id = 0;
  std::byte* memory = nullptr; // core_memory_bytes, 4 KiB aligned, identity mapped RAM
  unsigned index = 0;          // set by start_cores: the index it took, 0 if not started
};
using core_entry = void (*)(unsigned index, void* arg) noexcept;
// Starts the cores in `cores` (smp.cpp: linked only into images that call it), on the boot
// core, once, before any other core runs and after the composition's map_mmio calls: from
// the first start on, changing a present page mapping panics (no TLB shootdown). Each core
// is sent INIT, then SIPI to `trampoline` (a free, mapped 4 KiB page below 1 MiB, whose
// first bytes it overwrites) and a second SIPI if it has not answered within 1 ms; a core
// that has not reached its entry within 100 ms is sent INIT again (it waits, harmless) and
// skipped. A started core takes the next index (1, 2, ...), sets up its GDT, TSS, IDT (the
// boot core's), the boot core's control registers, PAT and x2APIC, and runs
// `entry(index, arg)` with interrupts enabled on its own stack; if entry returns the core
// halts with interrupts disabled. Returns the number started. Panics if the boot core's
// page tables lie above 4 GiB (the trampoline loads CR3 in 32-bit mode).
unsigned start_cores(std::uint64_t trampoline, core_spec* cores, unsigned count, core_entry entry,
                     void* arg) noexcept;

// --- stacks --------------------------------------------------------------------------------
// After setup the image runs on a stack of its own in .bss, this size, with an unmapped
// guard page below it: an overflow ends in "vtr: stack overflow" and a panic, not a triple
// fault or silent corruption. Double faults, NMIs and machine checks run on separate
// 16 KiB stacks.
inline constexpr std::size_t main_stack_bytes = 256 * 1024;
std::uint64_t main_stack_top() noexcept;

// --- interrupts ----------------------------------------------------------------------------
// timer_vector, msi_vector_base (line L of the interrupt sink is vector
// msi_vector_base + L) and msi_lines are in vectors.hpp, shared with the interrupt entry.
// Exceptions print a diagnosis and panic (vtr_panic_handler, the composition's).
// Routes device interrupts to `sink` (lines 0..63). Call before enabling device interrupts.
void set_interrupt_sink(exec::interrupt_source* sink) noexcept;
// The one set now, or null: for who replaces it for a while and then puts it back.
[[nodiscard]] exec::interrupt_source* interrupt_sink() noexcept;
using msi_message = machine::msi_message;
// The MSI address that targets APIC id `id` (Intel SDM 3 11.11.1): bits 19:12 hold the
// low eight bits of the destination. Ids above 255 fit only with the hypervisor's
// extended destination ID (KVM_FEATURE_MSI_EXT_DEST_ID: bits 14:8 of the id in address
// bits 11:5), up to 32767; else 0, as no MSI reaches the core without interrupt
// remapping (an IOMMU, not supported).
constexpr std::uint64_t msi_address(std::uint32_t id, bool ext_dest) noexcept {
  if (id > 255 && (!ext_dest || id > 0x7fff))
    return 0;
  return 0xfee00000ull | (std::uint64_t{id & 0xff} << 12) | (std::uint64_t{(id >> 8) & 0x7f} << 5);
}
// The MSI/MSI-X message that raises `line` on this core. Setup panics on a core MSIs
// cannot address (msi_address).
msi_message msi_for_line(unsigned line) noexcept;
// The same as a machine::interrupt_lines backend, for drivers generic over it.
struct apic_lines {
  [[nodiscard]] unsigned lines() const noexcept { return msi_lines; }
  [[nodiscard]] msi_message message_for(unsigned line) const noexcept { return msi_for_line(line); }
  void set_sink(exec::interrupt_source* s) noexcept { set_interrupt_sink(s); }
};
static_assert(machine::interrupt_lines<apic_lines, exec::interrupt_source>);
// Raises `line` through the local APIC (a self-IPI): the same path a device MSI takes.
void self_interrupt(unsigned line) noexcept;
// Raises `line` on the core with this APIC id (a fixed IPI to the line's vector), from any
// core: the cross-core doorbell (M3 review M3A-6). Every store before it is visible to
// that core when it takes the interrupt. A core with no sink drops the line.
void interrupt_apic(std::uint32_t apic_id, unsigned line) noexcept;
// Interrupts this core has taken since it started. The sink, MSI messages, self
// interrupts and idle wait above are this core's too: each core sets its own sink.
struct interrupt_counts {
  std::uint64_t timer = 0, device = 0;
};
interrupt_counts interrupts_taken() noexcept;

// The blocking event source for the run loop: arms the TSC deadline and halts until an
// interrupt arrives. Returns at once if a device interrupt is already pending. May return
// before the deadline with nothing due, never sleeps past it: the loop looks at its clock.
class idle_source {
public:
  bool poll() noexcept { return false; }
  void wait(time::instant deadline) noexcept;
};
static_assert(io::blocking_event_source<idle_source>);

// --- memory and devices --------------------------------------------------------------------
// Ensures [phys, phys+size) is mapped uncached and returns its (identity) address. A range
// inside memory already mapped write-back (the low GiBs, RAM) gets its own uncached 4 KiB
// pages; the rest of that memory stays write-back. Page tables come from a fixed pool of
// 32 (a split takes one or two): exhausting it is a panic.
volatile void* map_mmio(phys_addr phys, std::uint64_t size) noexcept;
// Whether the page mapping `addr` is present and uncached (PCD): for tests.
bool page_uncached(std::uint64_t addr) noexcept;
// Maps [phys, phys+size) write-combining (a framebuffer: stores are buffered and burst,
// reads are uncached) and returns its (identity) address. Sets PAT entry 4 to
// write-combining on this core (no mapping uses it otherwise) and maps the range's 2 MiB
// pages, or 4 KiB pages at its ends, with that entry; the rest of each GiB keeps its
// type. Call on the boot core before start_cores (a started core copies its PAT).
// nullptr, with nothing changed, for an empty range, one that wraps or lies past 128 TiB,
// or one whose page tables the pool cannot hold (see map_mmio).
volatile void* map_write_combining(phys_addr phys, std::uint64_t size) noexcept;
// Whether the page mapping `addr` is present and write-combining: for tests.
bool page_write_combining(std::uint64_t addr) noexcept;
// map_mmio as a machine::mmio_mapper.
struct uncached_mmio {
  volatile void* operator()(phys_addr phys, std::uint64_t size) const noexcept {
    return map_mmio(phys, size);
  }
};
static_assert(machine::mmio_mapper<uncached_mmio>);
// Memory as devices see it here (decision 0039): virtual is physical (the identity map),
// and DMA is cache-coherent (x86-64 snoops; decision 0018), so no maintenance.
struct identity_memory {
  static constexpr bool coherent = true;
  static phys_addr phys_of(const void* p) noexcept {
    return phys_addr{reinterpret_cast<std::uintptr_t>(p)};
  }
  static void clean(std::span<const std::byte>) noexcept {}
  static void invalidate(std::span<const std::byte>) noexcept {}
};
// A device that reaches all of memory at its physical address (QEMU's virtio devices; a
// device with a DMA mask takes a linear_dma_domain with a window instead).
using identity_dma = machine::linear_dma_domain<identity_memory>;
static_assert(machine::dma_domain<identity_dma>);

// PCI configuration through ports 0xcf8/0xcfc: the first 256 bytes of a function; past
// them a read gives all ones and a write is ignored (as for a missing register).
struct port_config_access {
  std::uint32_t read32(pci::address a, std::uint16_t off) noexcept;
  void write32(pci::address a, std::uint16_t off, std::uint32_t v) noexcept;
};
static_assert(pci::config_access<port_config_access>);

// PCI configuration through the firmware's ECAM window (the ACPI MCFG; PCIe 6.0 7.2.2: all
// 4 KiB of each function) for the buses it covers, through ports for any other bus (and for
// every bus when there is no window: `ecam` null).
struct pci_config_access {
  std::uintptr_t ecam = 0; // where bus 0's space would be (as the MCFG gives it), mapped
                           // uncached from first_bus to last_bus
  std::uint8_t first_bus = 0, last_bus = 0;

  [[nodiscard]] bool through_ecam(pci::address a) const noexcept {
    return ecam != 0 && a.bus >= first_bus && a.bus <= last_bus;
  }
  std::uint32_t read32(pci::address a, std::uint16_t off) noexcept {
    if (a.device >= 32 || a.function >= 8 || off >= 4096)
      return 0xffffffffu;
    if (through_ecam(a))
      return *reg(a, off);
    return port_config_access{}.read32(a, off);
  }
  void write32(pci::address a, std::uint16_t off, std::uint32_t v) noexcept {
    if (a.device >= 32 || a.function >= 8 || off >= 4096)
      return;
    if (through_ecam(a))
      *reg(a, off) = v;
    else
      port_config_access{}.write32(a, off, v);
  }

private:
  [[nodiscard]] volatile std::uint32_t* reg(pci::address a, std::uint16_t off) const noexcept {
    return reinterpret_cast<volatile std::uint32_t*>(
        ecam + ((std::uintptr_t{a.bus} << 20) | (std::uintptr_t{a.device} << 15) |
                (std::uintptr_t{a.function} << 12) | (off & 0xffcu)));
  }
};
static_assert(pci::config_access<pci_config_access>);

} // namespace vtr::x86_64
