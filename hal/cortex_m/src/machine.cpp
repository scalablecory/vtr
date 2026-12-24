// The Cortex-M machine: interrupts, time, idle, faults and exit (cortex_m.hpp).
#include <atomic>
#include <new>
#include <vtr/core/printf.hpp>
#include <vtr/cortex_m/cmsdk_timer.hpp>
#include <vtr/cortex_m/cmsdk_uart.hpp>
#include <vtr/cortex_m/cortex_m.hpp>
#include <vtr/machine/serial_line.hpp>
#include <vtr/time/tick_scale.hpp>

namespace vtr::cortex_m {
namespace {

// System control space (ARMv8-M ARM, D1.2): the NVIC and the system control block.
template <class T = std::uint32_t>
volatile T& scs(std::uintptr_t a) noexcept {
  return *reinterpret_cast<volatile T*>(a);
}
constexpr std::uintptr_t nvic_iser = 0xe000e100, nvic_icer = 0xe000e180, nvic_icpr = 0xe000e280,
                         nvic_ipr = 0xe000e400, nvic_stir = 0xe000ef00;
constexpr std::uintptr_t scb_ccr = 0xe000ed14, scb_shcsr = 0xe000ed24, scb_cfsr = 0xe000ed28,
                         scb_hfsr = 0xe000ed2c, scb_mmfar = 0xe000ed34, scb_bfar = 0xe000ed38;

void enable_irq(unsigned n) noexcept {
  scs(nvic_icpr + 4 * (n / 32)) = 1u << (n % 32);
  scs<std::uint8_t>(nvic_ipr + n) = 0xff; // lowest priority: nothing here nests
  scs(nvic_iser + 4 * (n / 32)) = 1u << (n % 32);
}

using uart_type = cmsdk_uart::uart<regs::mmio_bus<>>;
using timer_type = cmsdk_timer::timer<regs::mmio_bus<>>;
alignas(uart_type) std::byte uart_storage[sizeof(uart_type)];
alignas(timer_type) std::byte base_storage[sizeof(timer_type)];
alignas(timer_type) std::byte deadline_storage[sizeof(timer_type)];
uart_type* uart = nullptr; // nullptr until setup: output goes nowhere
timer_type* time_base = nullptr;
timer_type* deadline = nullptr;
board the_board{};
time::tick_scale scale{};
// Passes through zero of the time base, counted by its interrupt. 32 bits: at 25 MHz a
// pass takes 172 s, so this wraps after 23,000 years.
std::atomic<std::uint32_t> wraps{0};
exec::interrupt_source* sink = nullptr;
interrupt_counts counts{};

// Called only once the UART is there: until then nothing is put on the line.
struct uart_port {
  static bool room() noexcept { return uart->room(); }
  static void send(std::uint8_t c) noexcept { uart->send(static_cast<char>(c)); }
  // Before the time base runs, one tick for each look at the clock, and as many to a stall
  // as the driver's own bound.
  static std::uint64_t ticks() noexcept {
    static std::uint32_t looks = 0;
    return time_base ? cortex_m::ticks() : ++looks;
  }
  static std::uint64_t stall_ticks() noexcept { // 100 ms
    return time_base ? the_board.timer_hz / 10 : cmsdk_uart::max_polls;
  }
  static void pause() noexcept {}
};
constinit machine::serial_line<uart_port> uart_line;

struct serial_sink {
  void operator()(char c) noexcept {
    if (uart)
      uart_line.put(c);
  }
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
  // The console first, so that a refusal is read. A second call leaves it as it is.
  if (b.uart && time_base == nullptr) {
    uart = new (uart_storage) uart_type(regs::mmio_bus<>(b.uart));
    uart->init(b.uart_divider);
  }
  if (b.line_count > exec::interrupt_source::max_lines)
    panic("cortex-m: more interrupt lines than an interrupt_source has");
  if (time_base != nullptr)
    panic("cortex-m: setup is called once");
  the_board = b;
  if (!b.time_base || !b.deadline || b.timer_hz < 1000)
    panic("cortex-m: the board has no timers");
  scale = time::tick_scale::from_hz(b.timer_hz);
  time_base = new (base_storage) timer_type(regs::mmio_bus<>(b.time_base));
  deadline = new (deadline_storage) timer_type(regs::mmio_bus<>(b.deadline));
  deadline->stop();
  time_base->start(b.time_base_first, 0xffffffffu, true);
  enable_irq(b.time_base_irq);
  enable_irq(b.deadline_irq);
  for (unsigned l = 0; l < b.line_count; ++l)
    enable_irq(b.line_irq_base + l);
  // Faults are reported as themselves, not escalated to HardFault; a division by zero
  // traps instead of giving 0.
  scs(scb_shcsr) = scs(scb_shcsr) | (1u << 16) | (1u << 17) | (1u << 18);
  scs(scb_ccr) = scs(scb_ccr) | (1u << 4);
  if (b.stack_limit) // ARMv8-M: a push below MSPLIM is a UsageFault (STKOF)
    asm volatile("msr msplim, %0" ::"r"(b.stack_limit));
  cpu::dsb();
  cpu::isb();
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

std::uint64_t ticks() noexcept {
  if (!time_base)
    return 0;
  for (;;) {
    const std::uint32_t w = wraps.load(std::memory_order_acquire);
    const std::uint32_t c = time_base->count();
    const bool pending = time_base->passed_zero();
    if (wraps.load(std::memory_order_acquire) == w) // the handler did not run in between
      return cmsdk_timer::elapsed(w, c, pending);
  }
}

time::instant timer_clock::now() const noexcept {
  return time::instant{static_cast<std::int64_t>(scale.to_ns(ticks()))};
}

// --- interrupts -----------------------------------------------------------------------------
void set_interrupt_sink(exec::interrupt_source* s) noexcept { sink = s; }
unsigned nvic_lines::lines() const noexcept { return the_board.line_count; }
void enable_line(unsigned line) noexcept {
  if (line >= the_board.line_count)
    return;
  // The pending state stays: it may be a pulse that came while the line was shut.
  const unsigned irq = the_board.line_irq_base + line;
  scs(nvic_iser + 4 * (irq / 32)) = 1u << (irq % 32);
}
void self_interrupt(unsigned line) noexcept {
  if (line >= the_board.line_count)
    return;
  scs(nvic_stir) = the_board.line_irq_base + line;
  enable_line(line); // after the trigger: whichever comes first, the interrupt is taken
}
interrupt_counts interrupts_taken() noexcept { return counts; }

void idle_source::wait(time::instant until) noexcept {
  const std::uint32_t p = cpu::mask_interrupts();
  if (!(sink && sink->pending())) {
    const std::int64_t now = timer_clock{}.now().ns;
    if (until.ns > now) {
      // At least one tick, at most the counter's range (the loop calls again).
      std::uint64_t t = scale.to_ticks(static_cast<std::uint64_t>(until.ns - now));
      t = t == 0 ? 1 : (t > 0xffffffffu ? 0xffffffffu : t);
      deadline->start(static_cast<std::uint32_t>(t), static_cast<std::uint32_t>(t), true);
      cpu::wfi(); // wakes on a pending interrupt even with PRIMASK set
    }
  }
  cpu::restore_interrupts(p); // the interrupt that woke us is taken here
}

extern "C" void vtr_cm_irq() noexcept {
  std::uint32_t active;
  asm volatile("mrs %0, ipsr" : "=r"(active));
  const unsigned irq = active - 16; // exception number 16 is external interrupt 0
  const board& b = the_board;
  if (time_base && irq == b.time_base_irq) {
    if (time_base->passed_zero()) {
      time_base->clear();
      wraps.fetch_add(1, std::memory_order_release);
    }
    return;
  }
  if (deadline && irq == b.deadline_irq) {
    deadline->stop(); // one shot
    ++counts.timer;
    return;
  }
  if (irq >= b.line_irq_base && irq < b.line_irq_base + b.line_count) {
    // Shut until enable_line: a device that holds the line would otherwise interrupt again
    // as soon as this returns. The barrier: the write has arrived before the return.
    scs(nvic_icer + 4 * (irq / 32)) = 1u << (irq % 32);
    cpu::dsb();
    ++counts.device;
    if (sink)
      sink->raise(irq - b.line_irq_base);
    return;
  }
  ++counts.spurious;
}

// --- faults and exit ------------------------------------------------------------------------
namespace {
const char* fault_kind(std::uint32_t cfsr, std::uint32_t hfsr) noexcept {
  if (cfsr & (1u << 20))
    return "stack overflow (main stack limit)"; // UFSR.STKOF
  if (cfsr & (1u << 25))
    return "division by zero"; // UFSR.DIVBYZERO
  if (cfsr & (1u << 16))
    return "undefined instruction"; // UFSR.UNDEFINSTR
  if (cfsr & (1u << 24))
    return "unaligned access"; // UFSR.UNALIGNED
  if (cfsr & 0xffu)
    return "memory management fault";
  if (cfsr & 0xff00u)
    return "bus fault";
  if (hfsr & (1u << 30))
    return "escalated fault";
  return "fault";
}
} // namespace

extern "C" [[noreturn, gnu::used]] void vtr_cm_fault_report(const std::uint32_t* frame) noexcept {
  std::uint32_t active;
  asm volatile("mrs %0, ipsr" : "=r"(active));
  const std::uint32_t cfsr = scs(scb_cfsr), hfsr = scs(scb_hfsr);
  // A stack overflow leaves no frame to read: the hardware stopped stacking at the limit.
  const bool stkof = (cfsr & (1u << 20)) != 0;
  console_try_again();
  print("vtr exception %u: %s\n  cfsr %08x hfsr %08x mmfar %08x bfar %08x\n",
        static_cast<unsigned>(active & 0x1ff), fault_kind(cfsr, hfsr), static_cast<unsigned>(cfsr),
        static_cast<unsigned>(hfsr), static_cast<unsigned>(scs(scb_mmfar)),
        static_cast<unsigned>(scs(scb_bfar)));
  if (!stkof && frame)
    print("  pc %08x lr %08x r0 %08x r1 %08x r2 %08x r3 %08x\n", static_cast<unsigned>(frame[6]),
          static_cast<unsigned>(frame[5]), static_cast<unsigned>(frame[0]),
          static_cast<unsigned>(frame[1]), static_cast<unsigned>(frame[2]),
          static_cast<unsigned>(frame[3]));
  vtr_panic_handler("cpu exception", __FILE__, __LINE__);
}

// The stacked frame (r0 to r3, r12, lr, pc, xPSR) is on the main stack: this machine
// runs everything on it. A stack overflow fault comes with MSP at the limit, so the
// report runs on a small stack of its own.
extern "C" {
[[gnu::used]] alignas(8) std::byte vtr_cm_fault_stack[2048];
}
extern "C" [[gnu::naked]] void vtr_cm_fault() noexcept {
  asm volatile("mrs r0, msp\n\t"
               "ldr r1, =vtr_cm_fault_stack\n\t"
               "msr msplim, r1\n\t" // the fault stack's limit, not the main one's
               "add r1, r1, #2048\n\t"
               "mov sp, r1\n\t"
               "b vtr_cm_fault_report\n\t"
               ".ltorg");
}

extern "C" void vtr_cm_unexpected() noexcept {
  std::uint32_t active;
  asm volatile("mrs %0, ipsr" : "=r"(active));
  print("vtr exception %u: unexpected\n", static_cast<unsigned>(active & 0x1ff));
  vtr_panic_handler("unexpected exception", __FILE__, __LINE__);
}

// What the board's vector table names: the handlers above, unless the image defines its
// own routes (interrupt_hook.hpp), which run the image's hook and then the handler. Weak
// aliases, so an image without a hook has the same table and code.
extern "C" [[gnu::weak, gnu::alias("vtr_cm_unexpected")]] void vtr_cm_route_system() noexcept;
extern "C" [[gnu::weak, gnu::alias("vtr_cm_irq")]] void vtr_cm_route_irq() noexcept;

[[noreturn]] void halt() noexcept {
  cpu::irq_disable();
  for (;;)
    cpu::wfi();
}

[[noreturn]] void semihosting_exit(std::uint32_t status) noexcept {
  // SYS_EXIT_EXTENDED (0x20): r1 points at {reason, subcode}; ADP_Stopped_ApplicationExit
  // with subcode = the status QEMU exits with.
  static std::uint32_t block[2];
  block[0] = 0x20026;
  block[1] = status;
  register std::uint32_t r0 asm("r0") = 0x20;
  register std::uint32_t* r1 asm("r1") = block;
  asm volatile("bkpt 0xab" : "+r"(r0) : "r"(r1) : "memory");
  halt();
}

} // namespace vtr::cortex_m
