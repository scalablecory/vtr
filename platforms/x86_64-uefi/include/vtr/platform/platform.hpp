// The x86-64 UEFI platform (decision 0018): the composition root for no-OS images.
//
// The platform owns the machine: it takes the firmware handoff, exits boot services, sets
// up its own GDT, IDT and identity page tables, the x2APIC with a TSC-deadline timer, COM1
// and the memory map, then calls the application's `vtr::platform::app_main`. Everything
// here runs on one core with interrupts handled by `exec::interrupt_source`.
#pragma once

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/allocators/provider.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/platform/vectors.hpp>
#include <vtr/random/hardware.hpp>
#include <vtr/time/time.hpp>

namespace vtr::platform {

// --- serial console (COM1) -------------------------------------------------------------
void write(const char* s, std::size_t n) noexcept;
void write(const char* s) noexcept;
// printf subset: %d %i %u %x %X %s %c %p %%, with flags '0' '-', width, and l/ll/z.
void print(const char* fmt, ...) noexcept __attribute__((format(printf, 1, 2)));
void vprint(const char* fmt, va_list ap) noexcept;
std::size_t format(char* out, std::size_t n, const char* fmt, ...) noexcept
    __attribute__((format(printf, 3, 4)));
std::size_t vformat(char* out, std::size_t n, const char* fmt, va_list ap) noexcept;

// --- time ----------------------------------------------------------------------------------
// Invariant TSC, calibrated against firmware Stall(). Instant 0 is TSC 0 (VM power-on).
struct tsc_clock {
  [[nodiscard]] time::instant now() const noexcept;
};
static_assert(time::clock<tsc_clock>);
std::uint64_t tsc_hz() noexcept;

// --- entropy -------------------------------------------------------------------------------
// The bare-metal entropy source: RDSEED (a conditioned entropy source, NIST SP 800-90B/C),
// falling back to RDRAND (a DRBG reseeded from it) when RDSEED is absent or exhausted.
// Health checks per 64-bit word: bounded retries (RDSEED 128, RDRAND 10, as Intel
// recommends), a repetition-count test against the previous word, and rejection of the
// all-zero and all-ones words some broken parts return with the carry flag set. fill()
// returns false if no instruction exists or a check keeps failing; compositions treat that
// as fatal at start-up. The policy is random::hardware_source (tested on the host with a
// scripted fake); this supplies the instructions. Decision 0021.
struct x86_rng {
  static bool has_seed() noexcept; // CPUID.7.EBX[18]
  static bool has_rand() noexcept; // CPUID.1.ECX[30]
  static bool seed(std::uint64_t& v) noexcept;
  static bool rand(std::uint64_t& v) noexcept;
  static void pause() noexcept;
};
using cpu_entropy = random::hardware_source<x86_rng>;
static_assert(random::entropy_source<cpu_entropy>);

// --- stacks --------------------------------------------------------------------------------
// After ExitBootServices the image runs on a stack of its own in .bss, this size, with an
// unmapped guard page below it: an overflow ends in "vtr: stack overflow" and a failure
// exit, not a triple fault or silent corruption. Double faults, NMIs and machine checks
// run on separate 16 KiB stacks.
inline constexpr std::size_t main_stack_bytes = 256 * 1024;

// --- interrupts ----------------------------------------------------------------------------
// timer_vector, msi_vector_base (line L of the interrupt sink is vector
// msi_vector_base + L) and msi_lines are in vectors.hpp, shared with the interrupt entry.
// Routes device interrupts to `sink` (lines 0..63). Call before enabling device interrupts.
void set_interrupt_sink(exec::interrupt_source* sink) noexcept;
using msi_message = machine::msi_message;
// The MSI/MSI-X message that raises `line` on this core.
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

// The blocking event source for the run loop: arms the TSC deadline and halts until an
// interrupt arrives. Returns at once if a device interrupt is already pending.
class idle_source {
public:
  bool poll() noexcept { return false; }
  void wait(time::instant deadline) noexcept;
};
static_assert(io::blocking_event_source<idle_source>);

// --- memory and devices --------------------------------------------------------------------
// Physical memory left after the platform heap: for buffer pools and DMA rings. Every
// conventional region above 1 MiB, the largest memory_regions_max of them, largest first;
// an allocation comes from one region (nothing spans two).
inline constexpr std::size_t memory_regions_max = 32;
using memory_provider = alloc::region_provider<memory_regions_max>;
memory_provider& memory() noexcept;
// Bytes of the platform heap (the fallback for coroutine frames that fit no fixed block),
// taken from memory() at boot. The platform's default is 16 MiB; a composition sets its
// own by defining `const std::size_t vtr::platform::heap_bytes = ...;`.
extern const std::size_t heap_bytes;
// The default coroutine frame allocator (vtr_frame_allocate): fixed blocks in size classes,
// O(1), with the platform heap behind them for frames that fit no free block (counted).
struct frame_counters {
  std::size_t allocations = 0, fallbacks = 0, in_use = 0, largest = 0;
};
frame_counters default_frames() noexcept;
// Ensures [phys, phys+size) is mapped uncached and returns its (identity) address. A range
// inside memory already mapped write-back (the low GiBs, RAM) gets its own uncached 4 KiB
// pages; the rest of that memory stays write-back. Page tables come from a fixed pool of
// 32 (a split takes one or two): exhausting it is a panic.
volatile void* map_mmio(std::uint64_t phys, std::uint64_t size) noexcept;
namespace detail {
// Whether the page mapping `addr` is present and uncached (PCD): for tests.
bool page_uncached(std::uint64_t addr) noexcept;
} // namespace detail
// Identity DMA: device address == virtual address. Assumes cache-coherent DMA (true for
// x86-64 and virtio); recorded in decision 0018.
struct identity_dma {
  static constexpr bool coherent = true;
  device_address map(const lease& l) noexcept {
    return device_address{reinterpret_cast<std::uint64_t>(l.bytes().data())};
  }
  void unmap(const lease&) noexcept {}
  static std::uint64_t address_of(const void* p) noexcept {
    return reinterpret_cast<std::uint64_t>(p);
  }
};
static_assert(machine::dma_mapper<identity_dma>);
// map_mmio as a machine::mmio_mapper.
struct uncached_mmio {
  volatile void* operator()(std::uint64_t phys, std::uint64_t size) const noexcept {
    return map_mmio(phys, size);
  }
};
static_assert(machine::mmio_mapper<uncached_mmio>);
// The serial console as a machine::console.
struct serial_console {
  void write(std::string_view s) noexcept { print("%.*s", static_cast<int>(s.size()), s.data()); }
};
static_assert(machine::console<serial_console>);

// PCI configuration through ports 0xcf8/0xcfc (enough for the first 256 bytes).
struct port_config_access {
  std::uint32_t read32(pci::address a, std::uint16_t off) noexcept;
  void write32(pci::address a, std::uint16_t off, std::uint32_t v) noexcept;
};

// --- boot information ----------------------------------------------------------------------
struct boot_info {
  std::uint64_t rsdp = 0;
  std::uint64_t conventional_bytes = 0;
  unsigned memory_regions = 0;
  unsigned memory_map_allocations = 0; // pool buffers taken for the firmware memory map
  // TSC values at each stage.
  std::uint64_t tsc_entry = 0, tsc_calibrated = 0, tsc_exit_boot = 0, tsc_ready = 0;
};
const boot_info& info() noexcept;
// Prints the boot-stage timeline in milliseconds.
void print_boot_timing() noexcept;

// --- end of run ----------------------------------------------------------------------------
// Signals the result to a QEMU test harness (isa-debug-exit on port 0xf4, a no-op elsewhere)
// and powers off through UEFI runtime services.
[[noreturn]] void finish(int status) noexcept;

// Implemented by the application. Interrupts are enabled when it is called. Its return value
// is passed to finish().
int app_main() noexcept;

} // namespace vtr::platform
