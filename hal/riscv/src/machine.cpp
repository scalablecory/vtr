// The RV32 machine: traps, time, idle, the stack guard and exit (riscv.hpp).
#include <atomic>
#include <bit>
#include <new>
#include <vtr/core/printf.hpp>
#include <vtr/machine/serial_line.hpp>
#include <vtr/riscv/mtimer.hpp>
#include <vtr/riscv/ns16550.hpp>
#include <vtr/riscv/riscv.hpp>
#include <vtr/time/tick_scale.hpp>

// The trap vector and its stack. Every trap runs on the trap stack: mscratch holds its
// top outside a trap, and the entry swaps it with sp, so a stack overflow fault (sp in
// the guard) is reported from a stack that works. Traps do not nest (mstatus.MIE is
// cleared on entry and stays clear), so one stack serves all of them. The caller-saved
// registers are saved; the handler, compiled code, saves the rest it uses.
asm(R"(
  .section .text.vtr_rv_trap_entry,"ax",@progbits
  .globl vtr_rv_trap_entry
  .balign 4
vtr_rv_trap_entry:
  csrrw sp, mscratch, sp
  addi sp, sp, -64
  sw ra, 0(sp)
  sw t0, 4(sp)
  sw t1, 8(sp)
  sw t2, 12(sp)
  sw a0, 16(sp)
  sw a1, 20(sp)
  sw a2, 24(sp)
  sw a3, 28(sp)
  sw a4, 32(sp)
  sw a5, 36(sp)
  sw a6, 40(sp)
  sw a7, 44(sp)
  sw t3, 48(sp)
  sw t4, 52(sp)
  sw t5, 56(sp)
  sw t6, 60(sp)
  mv a0, sp
  .globl vtr_rv_trap_call
vtr_rv_trap_call:             # interrupted_frames.cpp describes the stack at this call
  call vtr_rv_route
  lw ra, 0(sp)
  lw t0, 4(sp)
  lw t1, 8(sp)
  lw t2, 12(sp)
  lw a0, 16(sp)
  lw a1, 20(sp)
  lw a2, 24(sp)
  lw a3, 28(sp)
  lw a4, 32(sp)
  lw a5, 36(sp)
  lw a6, 40(sp)
  lw a7, 44(sp)
  lw t3, 48(sp)
  lw t4, 52(sp)
  lw t5, 56(sp)
  lw t6, 60(sp)
  addi sp, sp, 64
  csrrw sp, mscratch, sp
  mret

  # An interrupt hook's call (interrupt_hook.hpp), from the image's route on the trap
  # stack: runs a0 on the interrupted stack, whose sp mscratch holds during a trap. A
  # trap inside it (a fault) must not stack over it there: mscratch points at this frame
  # on the trap stack meanwhile, and gets the interrupted sp back before the return. In a
  # section of its own, so an image without a hook drops it.
  .section .text.vtr_rv_call_on_interrupted_stack,"ax",@progbits
  .globl vtr_rv_call_on_interrupted_stack
  .balign 4
vtr_rv_call_on_interrupted_stack:
  addi sp, sp, -16
  sw ra, 12(sp)
  sw s0, 8(sp)
  mv s0, sp
  csrr t0, mscratch
  sw t0, 4(sp)
  csrr t1, mepc
  sw t1, 0(sp)                # for a backtrace alone
  csrw mscratch, s0
  andi sp, t0, -16
  .globl vtr_rv_switch_call
vtr_rv_switch_call:           # interrupted_frames.cpp describes this frame at this call
  jalr a0
  mv sp, s0
  lw t0, 4(sp)
  csrw mscratch, t0
  lw s0, 8(sp)
  lw ra, 12(sp)
  addi sp, sp, 16
  ret

  .section .bss.vtr_rv_trap_stack,"aw",@nobits
  .balign 16
vtr_rv_trap_stack:
  .space 2048
  .globl vtr_rv_trap_stack_top
vtr_rv_trap_stack_top:
)");

namespace vtr::riscv {
namespace {

template <unsigned Csr>
std::uint32_t read_csr() noexcept {
  std::uint32_t v;
  asm volatile("csrr %0, %1" : "=r"(v) : "i"(Csr));
  return v;
}
constexpr unsigned csr_mscratch = 0x340, csr_mepc = 0x341, csr_mcause = 0x342, csr_mtval = 0x343;

using bus = regs::mmio_bus<>;
using uart_type = ns16550::uart<bus>;
alignas(uart_type) std::byte uart_storage[sizeof(uart_type)];
uart_type* uart = nullptr; // nullptr until setup: output goes nowhere
regs::block<bus> mtime_regs, mtimecmp_regs;
volatile std::uint32_t* msip = nullptr;
bool have_timer = false;
board the_board{};
time::tick_scale scale{};
std::uint64_t start_ticks = 0;
// Software lines raised and not yet handed to the sink (decision 0038: 32-bit atomics are
// the widest lock-free ones on RV32).
std::atomic<std::uint32_t> soft_pending{0};
exec::interrupt_sink* sink = nullptr;
external_handler external = nullptr;
interrupt_counts counts{};

std::uint64_t mtime_now() noexcept { return mtimer::read_time(mtime_regs); }

// Called only once the UART is there: until then nothing is put on the line.
struct uart_port {
  static bool room() noexcept { return uart->room(); }
  static void send(std::uint8_t c) noexcept { uart->send(static_cast<char>(c)); }
  // Before the timer runs, one tick for each look at the clock, and as many to a stall as
  // the driver's own bound.
  static std::uint64_t ticks() noexcept {
    static std::uint32_t looks = 0;
    return have_timer ? mtime_now() : ++looks;
  }
  static std::uint64_t stall_ticks() noexcept { // 100 ms
    return have_timer ? the_board.timer_hz / 10 : ns16550::max_polls;
  }
  static void pause() noexcept {}
};
constinit machine::serial_line<uart_port> uart_line;
} // namespace

extern "C" [[gnu::used]] void vtr_rv_uart_put(char c) noexcept {
  if (uart)
    uart_line.put(c);
}
// Where every character of output goes: the board's NS16550 above, unless the image defines
// its own (console_hook.hpp). A weak alias, so an image without one has the same code.
extern "C" [[gnu::weak, gnu::alias("vtr_rv_uart_put")]] void vtr_rv_console_put(char c) noexcept;

namespace {
struct serial_sink {
  void operator()(char c) noexcept { vtr_rv_console_put(c); }
};

// Before each text. Says what a stall lost, once the UART takes text again: the print finds
// no stall then, so it is one call deep.
void begin_text() noexcept {
  if (const std::uint64_t lost = uart_line.begin()) [[unlikely]] {
    print("\nvtr: console: %llu characters lost\n", static_cast<unsigned long long>(lost));
    uart_line.not_told(lost);
  }
}
} // namespace

void setup(const board& b) noexcept {
  the_board = b;
  if (b.uart) {
    uart = new (uart_storage) uart_type(bus(b.uart));
    uart->init(b.uart_divisor);
  }
  if (!b.mtime || !b.mtimecmp || b.timer_hz < 1000)
    panic("riscv: the board has no machine timer");
  if (b.line_count > exec::interrupt_source::max_lines || (b.line_count && !b.msip))
    panic("riscv: more interrupt lines than the machine delivers");
  scale = time::tick_scale::from_hz(b.timer_hz);
  mtime_regs = regs::block<bus>(bus(b.mtime));
  mtimecmp_regs = regs::block<bus>(bus(b.mtimecmp));
  have_timer = true;
  mtimer::disarm(mtimecmp_regs);
  start_ticks = mtime_now();
  std::uint32_t enables = mie_mtie;
  if (b.msip) {
    msip = reinterpret_cast<volatile std::uint32_t*>(b.msip);
    *msip = 0;
    enables |= mie_msie;
  }
  asm volatile("csrw mie, %0" ::"r"(enables));
  if (b.stack_guard_bytes) {
    const std::uint32_t n = b.stack_guard_bytes;
    if (n < 8 || !std::has_single_bit(n) || b.stack_guard % n != 0)
      panic("riscv: the stack guard is not a naturally aligned power of two");
    // Entry 0, NAPOT (privileged architecture 3.7.1): address bits above the size, then a
    // one for each halving below it. Locked with no permission: machine mode is checked.
    const std::uint32_t addr = static_cast<std::uint32_t>(b.stack_guard >> 2) | ((n >> 3) - 1);
    const std::uint32_t cfg = 0x80u /* L */ | 0x18u /* A = NAPOT */;
    asm volatile("csrw pmpaddr0, %0\n\tcsrw pmpcfg0, %1" ::"r"(addr), "r"(cfg) : "memory");
  }
  cpu::fence();
}

// --- console --------------------------------------------------------------------------------
void console_try_again() noexcept { uart_line.try_again(); }

void write(const char* s, std::size_t n) noexcept {
  begin_text();
  serial_sink out;
  for (std::size_t i = 0; i < n; ++i)
    out(s[i]);
}
void write(const char* s) noexcept {
  std::size_t n = 0;
  while (s[n])
    ++n;
  write(s, n);
}
void vprint(const char* fmt, va_list ap) noexcept {
  begin_text();
  serial_sink s;
  vprintf_to(s, fmt, ap);
}
void print(const char* fmt, ...) noexcept {
  va_list ap;
  va_start(ap, fmt);
  vprint(fmt, ap);
  va_end(ap);
}
std::size_t vformat(char* out, std::size_t n, const char* fmt, va_list ap) noexcept {
  buffer_sink s{out, n};
  vprintf_to(s, fmt, ap);
  s.terminate();
  return s.len < n ? s.len : (n ? n - 1 : 0);
}
std::size_t format(char* out, std::size_t n, const char* fmt, ...) noexcept {
  va_list ap;
  va_start(ap, fmt);
  const std::size_t r = vformat(out, n, fmt, ap);
  va_end(ap);
  return r;
}

// --- time -----------------------------------------------------------------------------------
std::uint32_t timer_hz() noexcept { return the_board.timer_hz; }
std::uint64_t ticks() noexcept { return have_timer ? mtime_now() - start_ticks : 0; }
time::instant timer_clock::now() const noexcept {
  return time::instant{static_cast<std::int64_t>(scale.to_ns(ticks()))};
}

// --- interrupts -----------------------------------------------------------------------------
void set_interrupt_sink(exec::interrupt_sink* s) noexcept { sink = s; }
exec::interrupt_sink* interrupt_sink() noexcept { return sink; }
void set_external_handler(external_handler h) noexcept { external = h; }
unsigned soft_lines::lines() const noexcept { return the_board.line_count; }
void self_interrupt(unsigned line) noexcept {
  if (line >= the_board.line_count)
    return;
  soft_pending.fetch_or(1u << line, std::memory_order_release);
  *msip = 1;
}
interrupt_counts interrupts_taken() noexcept { return counts; }

void idle_source::wait(time::instant until) noexcept {
  if (!have_timer)
    return;
  const std::uint32_t p = cpu::mask_interrupts();
  if (!(sink && sink->pending()) && soft_pending.load(std::memory_order_acquire) == 0) {
    const std::uint64_t now = mtime_now() - start_ticks;
    const std::int64_t now_ns = static_cast<std::int64_t>(scale.to_ns(now));
    if (until.ns > now_ns) {
      // A compare already passed is pending at once, so the WFI returns: no lost deadline.
      // deadline_tick saturates, and so does the sum: a far deadline is never in the past.
      const std::uint64_t t = scale.deadline_tick(static_cast<std::uint64_t>(until.ns));
      const std::uint64_t at =
          t > ~std::uint64_t{0} - start_ticks ? ~std::uint64_t{0} : start_ticks + t;
      mtimer::set_compare(mtimecmp_regs, at);
      cpu::wfi(); // wakes on a pending enabled interrupt even with mstatus.MIE clear
    }
  }
  cpu::restore_interrupts(p); // the interrupt that woke us is taken here
}

// --- traps ----------------------------------------------------------------------------------
namespace {
const char* exception_kind(std::uint32_t cause) noexcept {
  switch (cause) {
  case 0:
    return "instruction address misaligned";
  case 1:
    return "instruction access fault";
  case 2:
    return "illegal instruction";
  case 3:
    return "breakpoint";
  case 4:
    return "load address misaligned";
  case 5:
    return "load access fault";
  case 6:
    return "store address misaligned";
  case 7:
    return "store access fault";
  case 11:
    return "environment call";
  default:
    return "exception";
  }
}

// The exit's semihosting ebreak is in flight: with no host to catch it (no debugger, or
// QEMU without -semihosting-config) it traps as a breakpoint, which then means "halt".
bool exiting = false;
// An exception is being reported: one more (in the report, the panic handler or the exit
// it calls) halts at once instead of reporting again on a stack that is running out.
bool reporting = false;

[[noreturn]] void report_exception(const std::uint32_t* saved, std::uint32_t cause) noexcept {
  if (cause == 3 && exiting) {
    write("vtr: exit without a semihosting host; halted\n");
    halt();
  }
  if (reporting) {
    // (After a stack overflow the exit's breakpoint arrives here as a store fault: the
    // nested entry runs on the overflowed stack, and its fault comes back on this one.)
    write("vtr: exception while reporting one; halted\n");
    halt();
  }
  reporting = true;
  console_try_again();
  const std::uint32_t epc = read_csr<csr_mepc>(), tval = read_csr<csr_mtval>();
  const std::uint32_t sp = read_csr<csr_mscratch>(); // the interrupted sp, swapped in entry
  const board& b = the_board;
  const bool in_guard = b.stack_guard_bytes && (cause == 5 || cause == 7) &&
                        tval >= b.stack_guard && tval - b.stack_guard < b.stack_guard_bytes;
  print("vtr exception %u: %s\n  mepc %08x mtval %08x sp %08x ra %08x a0 %08x a1 %08x\n",
        static_cast<unsigned>(cause),
        in_guard ? "stack overflow (stack guard)" : exception_kind(cause),
        static_cast<unsigned>(epc), static_cast<unsigned>(tval), static_cast<unsigned>(sp),
        static_cast<unsigned>(saved[0]), static_cast<unsigned>(saved[4]),
        static_cast<unsigned>(saved[5]));
  vtr_panic_handler("cpu exception", __FILE__, __LINE__);
}
} // namespace

extern "C" [[gnu::used]] void vtr_rv_trap(const std::uint32_t* saved) noexcept {
  const std::uint32_t cause = read_csr<csr_mcause>();
  if (!(cause & 0x80000000u))
    report_exception(saved, cause);
  switch (cause & 0x7fffffffu) {
  case 7: // machine timer: the idle deadline, one shot
    mtimer::disarm(mtimecmp_regs);
    ++counts.timer;
    return;
  case 3: {    // machine software: the lines self_interrupt raised
    *msip = 0; // before taking the bits: a raise after this traps again
    std::uint32_t bits = soft_pending.exchange(0, std::memory_order_acq_rel);
    while (bits) {
      const unsigned l = static_cast<unsigned>(std::countr_zero(bits));
      bits &= bits - 1;
      ++counts.device;
      if (sink)
        sink->raise(l);
    }
    return;
  }
  case 11: // machine external: the interrupt controller's
    if (external) {
      counts.device += external(sink);
      return;
    }
    [[fallthrough]];
  default: { // not enabled in mie: one that came anyway would come back at once, so disable it
    ++counts.spurious;
    const std::uint32_t bit = 1u << (cause & 31u);
    asm volatile("csrc mie, %0" ::"r"(bit));
    return;
  }
  }
}

// What the trap entry calls: the handler above, unless the image defines its own route
// (interrupt_hook.hpp), which runs the image's hook and then calls the handler. A weak
// alias, so an image without a hook has the same code as with a direct call.
extern "C" [[gnu::weak, gnu::alias("vtr_rv_trap")]] void
vtr_rv_route(const std::uint32_t* saved) noexcept;

// --- exit -----------------------------------------------------------------------------------
[[noreturn]] void halt() noexcept {
  cpu::irq_disable();
  for (;;)
    cpu::wfi();
}

[[noreturn]] void semihosting_exit(std::uint32_t status) noexcept {
  // SYS_EXIT_EXTENDED (0x20): a1 points at {reason, subcode}; ADP_Stopped_ApplicationExit
  // with subcode = the status QEMU exits with. The three instructions are uncompressed and
  // in one page, as the RISC-V semihosting specification (1.0, 2.1) requires.
  static std::uint32_t block[2];
  block[0] = 0x20026;
  block[1] = status;
  exiting = true;
  register std::uint32_t a0 asm("a0") = 0x20;
  register std::uint32_t* a1 asm("a1") = block;
  asm volatile(".option push\n\t"
               ".option norvc\n\t"
               ".balign 16\n\t"
               "slli zero, zero, 0x1f\n\t"
               "ebreak\n\t"
               "srai zero, zero, 7\n\t"
               ".option pop"
               : "+r"(a0)
               : "r"(a1)
               : "memory");
  halt();
}

} // namespace vtr::riscv
