// The RV32 machine backend (machine mode, one hart; the constrained profile on the
// RP2350's Hazard3 cores, decision 0041): traps through one direct-mode vector on a stack
// of their own, the machine timer as clock and idle deadline, interrupt lines delivered
// through the machine software interrupt, a PMP guard region below the main stack, an
// NS16550 console and semihosting exit; device lines through a PLIC (plic.hpp). No MMU, no
// heap, no Xh3irq (the RP2350's interrupt controller). The board's composition root owns
// reset and calls setup with the SoC's addresses.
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

namespace vtr::riscv {

// mstatus.MIE and the mie enables (privileged architecture 3.1.6, 3.1.9).
inline constexpr std::uint32_t mstatus_mie = 1u << 3;
inline constexpr std::uint32_t mie_msie = 1u << 3, mie_mtie = 1u << 7, mie_meie = 1u << 11;

namespace cpu {
#if defined(__riscv)
inline void irq_disable() noexcept {
  asm volatile("csrc mstatus, %0" ::"r"(mstatus_mie) : "memory");
}
inline void irq_enable() noexcept {
  asm volatile("csrs mstatus, %0" ::"r"(mstatus_mie) : "memory");
}
// Waits for an interrupt that is pending and enabled in mie, whether or not mstatus.MIE
// lets it be taken (privileged architecture 3.3.3).
inline void wfi() noexcept { asm volatile("wfi" ::: "memory"); }
inline void fence() noexcept { asm volatile("fence iorw, iorw" ::: "memory"); }
inline void pause() noexcept { asm volatile("nop"); }
// mstatus.MIE before masking, for restore_interrupts: a critical section that nests and
// may run in a trap handler.
inline std::uint32_t mask_interrupts() noexcept {
  std::uint32_t s;
  asm volatile("csrrc %0, mstatus, %1" : "=r"(s) : "r"(mstatus_mie) : "memory");
  return s & mstatus_mie;
}
inline void restore_interrupts(std::uint32_t s) noexcept {
  asm volatile("csrs mstatus, %0" ::"r"(s & mstatus_mie) : "memory");
}
#endif
} // namespace cpu

// --- what the board gives the machine -------------------------------------------------------
struct board {
  std::uintptr_t uart = 0;        // NS16550 registers (byte wide, one byte apart)
  std::uint16_t uart_divisor = 0; // UART clock / (16 * baud)
  std::uintptr_t mtime = 0;       // the machine timer's counter, low word first
  std::uintptr_t mtimecmp = 0;    // this hart's compare register, low word first
  std::uint32_t timer_hz = 0;     // mtime's rate
  std::uintptr_t msip = 0;        // this hart's software interrupt: write 1 raises, 0 clears
  unsigned line_count = 0;        // software lines, at most exec::interrupt_source::max_lines
  // The guard below the main stack: a power of two of at least 8 bytes, aligned to its
  // size. PMP entry 0 is locked over it with no access, so a push into it faults in
  // machine mode too. 0: no guard.
  std::uintptr_t stack_guard = 0;
  std::uint32_t stack_guard_bytes = 0;
};

// With interrupts masked, once: the console, the timer (disarmed) and the software
// interrupt, their enables in mie, and the stack guard. The trap vector and its stack are
// installed by the board's reset code before anything can trap (vtr_rv_trap_entry,
// vtr_rv_trap_stack_top). Panics on a board without a timer or one below 1 kHz, or a
// guard that is not a naturally aligned power of two.
void setup(const board& b) noexcept;

// --- serial console (NS16550) ---------------------------------------------------------------
// write and print wait for the UART, and lose nothing on one that sends at 9,600 baud or
// more. One that takes nothing costs the first of them 100 ms (before setup has the timer,
// ns16550::max_polls looks); each one after that looks at it once and drops its text, until
// a look finds room. Then a line says how many characters were lost (machine::serial_line).
// An image's own console (console_hook.hpp) has its own bound.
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
  void write(std::string_view s) noexcept { riscv::write(s.data(), s.size()); }
};
static_assert(machine::console<serial_console>);

// --- time -----------------------------------------------------------------------------------
// mtime's ticks since setup, as nanoseconds (instant 0 is setup). mtime is 64 bits: it
// does not wrap in the machine's lifetime.
struct timer_clock {
  [[nodiscard]] time::instant now() const noexcept;
};
static_assert(time::clock<timer_clock>);
std::uint32_t timer_hz() noexcept;
std::uint64_t ticks() noexcept;

// --- interrupts -----------------------------------------------------------------------------
// Line L of the sink is bit L of a pending word: self_interrupt sets it and raises the
// machine software interrupt, whose handler hands every set bit to the sink. Device lines
// come from an external interrupt controller (plic.hpp), numbered after these.
void set_interrupt_sink(exec::interrupt_source* sink) noexcept;
[[nodiscard]] exec::interrupt_source* interrupt_sink() noexcept;
// The machine external interrupt's handler (an interrupt controller's): hands what fired
// to `sink` (which may be null) and returns how many lines it raised. Installed with
// interrupts masked; null (the default) treats the interrupt as spurious.
using external_handler = unsigned (*)(exec::interrupt_source* sink) noexcept;
void set_external_handler(external_handler h) noexcept;
using msi_message = machine::msi_message;
struct soft_lines {
  [[nodiscard]] unsigned lines() const noexcept;
  // No MSIs on this machine: {0, 0} for every line.
  [[nodiscard]] msi_message message_for(unsigned) const noexcept { return {}; }
  void set_sink(exec::interrupt_source* s) noexcept { set_interrupt_sink(s); }
};
static_assert(machine::interrupt_lines<soft_lines, exec::interrupt_source>);
void self_interrupt(unsigned line) noexcept;
struct interrupt_counts {
  std::uint32_t timer = 0, device = 0, spurious = 0;
};
interrupt_counts interrupts_taken() noexcept;

// The blocking event source for the run loop: arms mtimecmp and waits for an interrupt
// (WFI). Returns at once if a line is already pending.
class idle_source {
public:
  bool poll() noexcept { return false; }
  void wait(time::instant deadline) noexcept;
};
static_assert(io::blocking_event_source<idle_source>);

// --- end of run -----------------------------------------------------------------------------
// Semihosting SYS_EXIT_EXTENDED with `status` (the RISC-V semihosting sequence: slli,
// ebreak, srai; QEMU exits with it given -semihosting-config enable=on). Without a
// debugger it is a breakpoint exception, reported as one. Then waits for interrupts with
// them masked.
[[noreturn]] void semihosting_exit(std::uint32_t status) noexcept;
[[noreturn]] void halt() noexcept;

// --- trap entry, for the board's reset code -------------------------------------------------
// The direct-mode trap vector (4-byte aligned): swaps sp with mscratch, which holds
// vtr_rv_trap_stack_top while the hart runs outside a trap.
extern "C" void vtr_rv_trap_entry() noexcept;
extern "C" std::byte vtr_rv_trap_stack_top[];

} // namespace vtr::riscv
