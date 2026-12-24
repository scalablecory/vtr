// The Cortex-M machine backend (ARMv8-M Mainline, Secure state; phase 8's constrained
// profile): the NVIC, the stack-limit register as the main stack's guard, the fault
// handlers, two CMSDK APB timers (a free-running time base and a one-shot deadline), the
// CMSDK APB UART console and semihosting exit. No MMU, no MPU regions, no heap, one core.
// The board's composition root (platforms/mps2-an505) owns the vector table and calls
// setup with the SoC's addresses and interrupt numbers.
#pragma once

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vtr/core/panic.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/time/time.hpp>

namespace vtr::cortex_m {

namespace cpu {
#if defined(__arm__)
inline void irq_disable() noexcept { asm volatile("cpsid i" ::: "memory"); }
inline void irq_enable() noexcept { asm volatile("cpsie i" ::: "memory"); }
inline void wfi() noexcept { asm volatile("dsb\n\twfi" ::: "memory"); }
inline void isb() noexcept { asm volatile("isb" ::: "memory"); }
inline void dsb() noexcept { asm volatile("dsb" ::: "memory"); }
inline void pause() noexcept { asm volatile("nop"); }
// PRIMASK before masking, for restore_interrupts: a critical section that nests and may
// run in a handler.
inline std::uint32_t mask_interrupts() noexcept {
  std::uint32_t p;
  asm volatile("mrs %0, primask\n\tcpsid i" : "=r"(p)::"memory");
  return p;
}
inline void restore_interrupts(std::uint32_t p) noexcept {
  asm volatile("msr primask, %0" ::"r"(p) : "memory");
}
#endif
} // namespace cpu

// --- what the board gives the machine -------------------------------------------------------
struct board {
  std::uintptr_t uart = 0;        // CMSDK APB UART registers
  std::uint32_t uart_divider = 0; // peripheral clock / baud rate
  std::uintptr_t time_base = 0;   // CMSDK APB timer, free-running
  std::uintptr_t deadline = 0;    // CMSDK APB timer, armed by the idle wait
  unsigned time_base_irq = 0;     // their external interrupt numbers
  unsigned deadline_irq = 0;
  std::uint32_t timer_hz = 0;     // their clock
  unsigned line_irq_base = 0;     // interrupt line L is external interrupt base + L
  unsigned line_count = 0;        // at most exec::interrupt_source::max_lines
  std::uintptr_t stack_limit = 0; // the main stack's lowest address (MSPLIM)
  // The time base's first count: it passes zero after this many ticks, then every 2^32.
  // Below the maximum the clock starts late (at 2^32 - 1 - first ticks), so a board can
  // put the first pass through zero, and its interrupt, inside every run.
  std::uint32_t time_base_first = 0xffffffffu;
};

// With interrupts masked, once: the console, the timers and their interrupts, the
// interrupt lines (enabled, lowest priority), the stack limit and the fault handlers'
// enables (MemManage, BusFault, UsageFault; division by zero traps). Panics on a board
// without timers, with a timer clock below 1 kHz or with too many lines, and when called a
// second time: the clock would start again.
void setup(const board& b) noexcept;

// --- serial console (CMSDK UART) ------------------------------------------------------------
// write and print wait for the UART, and lose nothing on one that sends at 9,600 baud or
// more. One that takes nothing costs the first of them 100 ms (before setup has the timers,
// cmsdk_uart::max_polls looks); each one after that looks at it once and drops its text,
// until a look finds room. Then a line says how many characters were lost
// (machine::serial_line).
//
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
struct serial_console {
  void write(std::string_view s) noexcept { cortex_m::write(s.data(), s.size()); }
};
static_assert(machine::console<serial_console>);

// --- time -----------------------------------------------------------------------------------
// The time base timer's ticks since setup, as nanoseconds (instant 0 is setup).
struct timer_clock {
  [[nodiscard]] time::instant now() const noexcept;
};
static_assert(time::clock<timer_clock>);
std::uint32_t timer_hz() noexcept;
// Ticks of the time base since setup (64 bits: its passes through zero are counted).
std::uint64_t ticks() noexcept;

// --- interrupts -----------------------------------------------------------------------------
// Line L of the sink is external interrupt line_irq_base + L, open from setup on; a device
// that raises one, or self_interrupt, wakes the run loop. The handler shuts the line it
// takes, so a device that holds it does not interrupt again and again before its driver has
// run.

// Opens a line that its interrupt shut, after the driver serviced the device. An
// interrupt_source's wait calls this; a program that serves its device without one calls it
// itself. An interrupt that came while the line was shut was kept (several as one) and is
// taken now. So a device that held the line past the handler, as one served by a coroutine
// does, brings one more interrupt after this with nothing to serve (the NVIC marks a line
// still held at the handler's return as pending, and keeps that when the device lets go):
// ask the device. Ignores a line the board does not have.
void enable_line(unsigned line) noexcept;
// How a wait opens a line here.
struct line_gate {
  static void open(unsigned line) noexcept { enable_line(line); }
};
// The source for this machine: its wait opens the line (decision 0237).
using interrupt_source = exec::basic_interrupt_source<line_gate>;
void set_interrupt_sink(interrupt_source* sink) noexcept;
using msi_message = machine::msi_message;
struct nvic_lines {
  [[nodiscard]] unsigned lines() const noexcept;
  // No MSIs on this machine: {0, 0} for every line.
  [[nodiscard]] msi_message message_for(unsigned) const noexcept { return {}; }
  void set_sink(interrupt_source* s) noexcept { set_interrupt_sink(s); }
};
static_assert(machine::interrupt_lines<nvic_lines, interrupt_source>);
// Sets line's interrupt pending through the NVIC's software trigger (STIR), and opens the
// line: one that only software raises needs no enable_line.
void self_interrupt(unsigned line) noexcept;
struct interrupt_counts {
  std::uint32_t timer = 0, device = 0, spurious = 0;
};
interrupt_counts interrupts_taken() noexcept;

// The blocking event source for the run loop: arms the deadline timer and waits for an
// interrupt (WFI). Returns at once if a line is already pending.
class idle_source {
public:
  bool poll() noexcept { return false; }
  void wait(time::instant deadline) noexcept;
};
static_assert(io::blocking_event_source<idle_source>);

// --- end of run -----------------------------------------------------------------------------
// Semihosting SYS_EXIT_EXTENDED with `status` (QEMU exits with it, given
// -semihosting-config enable=on); without a debugger attached it would trap, so it is
// only called when the board says semihosting is there. Then waits for interrupts with
// them masked.
[[noreturn]] void semihosting_exit(std::uint32_t status) noexcept;
[[noreturn]] void halt() noexcept;

// --- exception entry, for the board's vector table ------------------------------------------
// The table names the routes: weak aliases of the irq and unexpected handlers, which an
// image's interrupt hook replaces (interrupt_hook.hpp).
extern "C" void vtr_cm_fault() noexcept;        // HardFault, MemManage, BusFault, UsageFault
extern "C" void vtr_cm_route_irq() noexcept;    // every external interrupt
extern "C" void vtr_cm_route_system() noexcept; // NMI, SVCall, PendSV, SysTick, DebugMon
extern "C" void vtr_cm_irq() noexcept;          // the HAL's handlers behind the routes
extern "C" void vtr_cm_unexpected() noexcept;

} // namespace vtr::cortex_m
