// An image's own code inside an interrupt handler (each no-OS HAL's interrupt_hook.hpp),
// booted under QEMU on x86-64, AArch64 (UEFI and kernel), RV32 and Cortex-M. The image
// hooks a timer interrupt and raises it: on x86-64, AArch64 and RV32 the machine's own
// timer, armed by the idle source's wait (the IDT's timer vector, the IRQ vector, the
// machine timer cause); on Cortex-M SysTick, which the HAL has no use for, armed here,
// with the image spinning until it fires (the throwing image hooks the HAL's deadline
// timer, an external interrupt, so both of the HAL's routes run a hook). Cases, each
// printing a line the QEMU test expects:
// - hook: the hook runs, inside the handler (x86-64: interrupts masked; AArch64: on
//   SP_EL1; RV32: mstatus.MIE clear and mcause the timer's; Cortex-M: IPSR is SysTick);
// - another interrupt (x86-64, RV32 and Cortex-M: a software-raised interrupt line) is
//   handled by the HAL as before, and does not run the hook. AArch64's hook is on the
//   IRQ vector, which every interrupt shares, so there the line runs it too;
// - SSE (x86-64): a timer interrupt in an assembly spin holding xmm0 and a non-default
//   MXCSR leaves both as they were though the hook writes xmm0, and the hook sees the
//   default MXCSR;
// - backtrace: _Unwind_Backtrace from inside the hook. On the DWARF targets the walk ends
//   cleanly at HAL code with no unwind entry: on x86-64 and AArch64 four frames, the
//   trace function, the hook, the route and the entry stub; on RV32 three, the trace
//   function, the hook and the switch to the interrupted stack. On Cortex-M it crosses
//   the EXC_RETURN (libraries/core/unwind's ehabi_exception.hpp) into the interrupted
//   function, found at the interrupted pc, and goes on to its caller and up.
// On RV32 the image also reports how much of the 2 KiB trap stack the trap used (the hook
// runs on the interrupted stack, so a backtrace there leaves the trap stack untouched).
//
// With VTR_INTERRUPT_HOOK_THROW the hook instead throws (through a pointer the compiler
// cannot see through, so it keeps the throw): the hook is `noexcept`, so the image ends in
// std::terminate. Except on AArch64, the other-line case runs first.
#include <cstddef>
#include <cstdint>

#include <vtr/platform/platform.hpp>
#include <vtr/unwind/abi.hpp>

#if defined(__x86_64__)
#include <vtr/x86_64/cpu.hpp>
#include <vtr/x86_64/interrupt_hook.hpp>
#elif defined(__aarch64__)
#include <vtr/aarch64/interrupt_hook.hpp>
#elif defined(__riscv)
#include <vtr/riscv/interrupt_hook.hpp>
#elif defined(__arm__)
#include <vtr/cortex_m/interrupt_hook.hpp>
#endif

using namespace vtr::unwind;

namespace {

using word = native_arch::word;

volatile int sink = 0;
volatile unsigned hook_calls = 0;
volatile bool in_handler = false;

// ---- the architecture's side: whether the hook runs in the handler, and the raise

#if defined(__x86_64__)
bool running_in_handler() noexcept {
  std::uint64_t flags;
  asm volatile("pushfq\n\tpopq %0" : "=r"(flags));
  return (flags & (1U << 9)) == 0; // IF clear: the interrupt gate masked interrupts
}
#elif defined(__aarch64__)
bool running_in_handler() noexcept {
  std::uint64_t spsel;
  asm volatile("mrs %0, spsel" : "=r"(spsel));
  return spsel == 1; // on SP_EL1: the image itself runs on SP_EL0
}
#elif defined(__riscv)
bool running_in_handler() noexcept {
  std::uint32_t status, cause;
  asm volatile("csrr %0, mstatus\n\tcsrr %1, mcause" : "=r"(status), "=r"(cause));
  return (status & (1U << 3)) == 0 && cause == vtr::riscv::machine_timer_cause;
}
#elif defined(__arm__)
#if defined(VTR_INTERRUPT_HOOK_THROW)
// The deadline timer: external interrupt 3 (platforms/mps2-an505/src/startup.cpp).
constexpr unsigned hooked_exception = 16 + 3;
#else
#define VTR_INTERRUPT_HOOK_SYSTICK 1
constexpr unsigned hooked_exception = vtr::cortex_m::systick_exception;
#endif
bool running_in_handler() noexcept { return vtr::cortex_m::active_exception() == hooked_exception; }
#if defined(VTR_INTERRUPT_HOOK_SYSTICK)
// SysTick (ARMv8-M ARM B11.1): control and status, reload value, current value.
volatile std::uint32_t& syst(std::uintptr_t at) noexcept {
  return *reinterpret_cast<volatile std::uint32_t*>(at); // NOLINT(performance-no-int-to-ptr)
}
constexpr std::uintptr_t syst_csr = 0xe000e010, syst_rvr = 0xe000e014, syst_cvr = 0xe000e018;
#endif
#endif

#if defined(__x86_64__)
// The interrupted code's SSE state survives the hook: the hook writes xmm0 and reads
// MXCSR (which it should find at the default) on every call; the case holds a pattern in
// xmm0 and a non-default MXCSR (round toward zero) across a timer interrupt.
volatile std::uint32_t hook_mxcsr = 0;
void hook_uses_sse() noexcept {
  std::uint32_t mxcsr;
  asm volatile("stmxcsr %0\n\tpcmpeqd %%xmm0, %%xmm0" : "=m"(mxcsr)::"xmm0");
  hook_mxcsr = mxcsr;
}
#endif

// A return address as _Unwind_GetIP reports it: on Arm without the Thumb bit.
word ip_of(void* return_address) {
  const auto address = reinterpret_cast<word>(return_address);
#if defined(VTR_UNWIND_EHABI)
  return address & ~word{1};
#else
  return address;
#endif
}

// ---- the backtrace from inside the hook

struct trace_log {
  word pcs[16]{};
  int before[16]{}; // _Unwind_GetIPInfo's "before the instruction": an interrupted pc
  int count = 0;
};
trace_log log;
reason trace_reason = reason::no_reason;
word return_into_hook = 0;  // where trace_from_hook returns
word return_into_route = 0; // where the hook returns
word return_into_main = 0;  // where wait_for_hook returns (app_main's callee)

reason record_frame(context* frame, void* argument) noexcept {
  auto* entry = static_cast<trace_log*>(argument);
  if (entry->count < 16) {
    entry->pcs[entry->count] = _Unwind_GetIPInfo(frame, &entry->before[entry->count]);
  }
  ++entry->count;
  return reason::no_reason;
}

[[gnu::noinline]] void trace_from_hook() noexcept {
  return_into_hook = ip_of(__builtin_return_address(0));
  trace_reason = _Unwind_Backtrace(&record_frame, &log);
  sink = sink + 1; // not a tail call
}

#if defined(VTR_INTERRUPT_HOOK_THROW)
[[gnu::noinline]] void throw_in_handler() { throw 42; }
// Called through a pointer that may throw: the compiler cannot prove the hook never
// throws, so it keeps the throw and the hook's terminate.
void (*volatile throw_fn)() = &throw_in_handler;
#endif

[[gnu::noinline]] void on_interrupt() noexcept {
  const unsigned calls = hook_calls;
  hook_calls = calls + 1;
#if defined(VTR_INTERRUPT_HOOK_SYSTICK)
  syst(syst_csr) = 0; // one shot: stop the counter
#endif
#if defined(__x86_64__)
  hook_uses_sse();
#endif
  if (calls != 0) {
    return;
  }
  return_into_route = ip_of(__builtin_return_address(0));
  in_handler = running_in_handler();
#if defined(VTR_INTERRUPT_HOOK_THROW)
  throw_fn();
#endif
  trace_from_hook();
  sink = sink + 1; // not a tail call
}

} // namespace

#if defined(__x86_64__)
VTR_X86_64_INTERRUPT_HOOK(vtr::x86_64::timer_vector, &on_interrupt)
#elif defined(__aarch64__)
VTR_AARCH64_INTERRUPT_HOOK(vtr::aarch64::irq_vector, &on_interrupt)
#elif defined(__riscv)
VTR_RISCV_INTERRUPT_HOOK(vtr::riscv::machine_timer_cause, &on_interrupt)
#elif defined(__arm__)
VTR_CORTEX_M_INTERRUPT_HOOK(hooked_exception, &on_interrupt)
#endif

namespace {

#if defined(__riscv)
constexpr std::size_t trap_stack_bytes = 2048; // hal/riscv's trap stack
constexpr std::byte paint{0xa5};
// The trap stack's lowest byte (as an address: the symbol is its top, an array GCC would
// see indexed below its start).
volatile std::byte* trap_stack_bottom() noexcept {
  const auto top = reinterpret_cast<std::uintptr_t>(vtr::riscv::vtr_rv_trap_stack_top);
  return reinterpret_cast<volatile std::byte*>(top - trap_stack_bytes); // NOLINT
}
#endif

// Raises the timer interrupt and waits, a bounded time, for the hook.
[[gnu::noinline]] void wait_for_hook() {
  return_into_main = ip_of(__builtin_return_address(0));
#if defined(VTR_INTERRUPT_HOOK_SYSTICK)
  // 1 ms of the 20 MHz processor clock, counted down from the reload value, then the
  // exception; the hook stops it. The spin is the code the exception interrupts.
  syst(syst_rvr) = 20'000 - 1;
  syst(syst_cvr) = 0;
  syst(syst_csr) = 0x7; // enable, interrupt, processor clock
  for (std::uint32_t i = 0; i < 100'000'000 && hook_calls == 0; ++i) {
    sink = sink + 1;
  }
#else
  vtr::platform::idle_source idle;
  for (int attempts = 0; attempts < 1000 && hook_calls == 0; ++attempts) {
    idle.wait(vtr::platform::clock{}.now() + vtr::time::milliseconds(1));
  }
#endif
  sink = sink + 1; // not a tail call
}

[[maybe_unused]] bool hook_case() {
  const bool ok = hook_calls >= 1 && in_handler;
  vtr::platform::print("interrupt hook %s: %u calls, in the handler %d\n", ok ? "ok" : "FAILED",
                       static_cast<unsigned>(hook_calls), in_handler ? 1 : 0);
  return ok;
}

[[maybe_unused]] bool backtrace_case() {
  // pcs[0] is in trace_from_hook; pcs[1] returns into the hook, pcs[2] into the route.
  bool ok =
      trace_reason == reason::end_of_stack && log.count >= 3 && log.pcs[1] == return_into_hook;
#if defined(VTR_UNWIND_EHABI)
  // GCC may tail-call the hook from the route, which then leaves no frame: the hook
  // returns straight to the EXC_RETURN value.
  int next = 2;
  if (!ehabi::exception_return(return_into_route)) {
    ok = ok && log.pcs[2] == return_into_route;
    next = 3;
  }
  // Past the EXC_RETURN: the interrupted pc in wait_for_hook (looked up at the pc), then
  // its return into the caller.
  const auto interrupted = reinterpret_cast<word>(_Unwind_FindEnclosingFunction(
      reinterpret_cast<void*>(static_cast<std::uintptr_t>(log.pcs[next])))); // NOLINT
  ok = ok && log.count >= next + 2 &&
       interrupted == (reinterpret_cast<word>(&wait_for_hook) & ~word{1}) &&
       log.before[next] == 1 && log.before[next - 1] == 0 && log.pcs[next + 1] == return_into_main;
#elif defined(__riscv)
  // The third frame is the HAL's switch to the interrupted stack, with no unwind entry:
  // the walk ends there.
  ok = ok && log.pcs[2] == return_into_route && log.count == 3;
#else
  // The fourth frame is the HAL's entry stub, with no unwind entry: the walk ends there.
  ok = ok && log.pcs[2] == return_into_route && log.count == 4;
#endif
  vtr::platform::print("interrupt hook backtrace %s: %d frames, reason %d\n", ok ? "ok" : "FAILED",
                       log.count, static_cast<int>(trace_reason));
  if (!ok) {
    for (int i = 0; i < log.count && i < 16; ++i) {
      vtr::platform::print("  frame %d: pc %lx%s\n", i, static_cast<unsigned long>(log.pcs[i]),
                           log.before[i] != 0 ? " (interrupted)" : "");
    }
  }
  return ok;
}

// A software-raised interrupt line: the HAL's own handling, and the hook only where it
// shares the vector (AArch64's IRQ).
[[maybe_unused]] bool other_line_case() {
  const unsigned calls = hook_calls;
#if defined(__aarch64__)
  vtr::platform::self_interrupt(0);
  for (int i = 0; i < 10'000'000 && hook_calls == calls; ++i) {
    sink = sink + 1;
  }
  const bool ok = hook_calls == calls + 1;
  vtr::platform::print("interrupt hook other line %s: hook calls +%u (the shared IRQ vector)\n",
                       ok ? "ok" : "FAILED", hook_calls - calls);
#else
  const auto device = vtr::platform::interrupts_taken().device;
  vtr::platform::self_interrupt(0);
  for (int i = 0; i < 10'000'000 && vtr::platform::interrupts_taken().device == device; ++i) {
    sink = sink + 1;
  }
  const auto taken = static_cast<unsigned>(vtr::platform::interrupts_taken().device - device);
  const bool ok = taken == 1 && hook_calls == calls;
  vtr::platform::print("interrupt hook other line %s: device interrupts +%u, hook calls +%u\n",
                       ok ? "ok" : "FAILED", taken, hook_calls - calls);
#endif
  return ok;
}

#if defined(__x86_64__)
// The timer, armed directly (IA32_TSC_DEADLINE), interrupts an assembly spin that holds a
// pattern in xmm0 and round-toward-zero in MXCSR until the hook has run.
[[maybe_unused]] bool sse_case() {
  const unsigned calls = hook_calls;
  constexpr std::uint64_t pattern = 0x0123456789abcdefULL;
  static const std::uint32_t toward_zero = 0x7f80; // every exception masked
  std::uint32_t saved_mxcsr = 0, mxcsr_after = 0;
  std::uint64_t held = 0;
  asm volatile("stmxcsr %0" : "=m"(saved_mxcsr));
  vtr::x86_64::cpu::wrmsr(0x6e0, vtr::x86_64::cpu::rdtsc() + 1'000'000);
  asm volatile("ldmxcsr %[tz]\n\t"
               "movq %[pattern], %%xmm0\n\t"
               "mov $200000000, %%ecx\n"
               "1:\n\t"
               "pause\n\t"
               "cmpl %[calls], %[hook]\n\t"
               "jne 2f\n\t"
               "dec %%ecx\n\t"
               "jnz 1b\n"
               "2:\n\t"
               "movq %%xmm0, %[held]\n\t"
               "stmxcsr %[after]\n\t"
               "ldmxcsr %[saved]"
               : [held] "=r"(held), [after] "=m"(mxcsr_after)
               : [tz] "m"(toward_zero), [pattern] "r"(pattern), [calls] "r"(calls),
                 [hook] "m"(hook_calls), [saved] "m"(saved_mxcsr)
               : "xmm0", "ecx", "cc", "memory");
  const bool ok =
      hook_calls != calls && held == pattern && mxcsr_after == toward_zero && hook_mxcsr == 0x1f80;
  vtr::platform::print("interrupt hook sse %s: xmm0 %s, mxcsr %x after, %x in the hook\n",
                       ok ? "ok" : "FAILED", held == pattern ? "kept" : "CHANGED",
                       static_cast<unsigned>(mxcsr_after), static_cast<unsigned>(hook_mxcsr));
  return ok;
}
#endif

int run_cases() {
#if defined(__riscv)
  for (std::size_t i = 0; i < trap_stack_bytes; ++i) {
    trap_stack_bottom()[i] = paint;
  }
#endif
#if defined(VTR_INTERRUPT_HOOK_THROW)
#if !defined(__aarch64__)
  // First the hook's absence on another line: a hook run there would throw before the
  // line below is printed.
  if (!other_line_case()) {
    return 1;
  }
#endif
  vtr::platform::print("interrupt hook fatal: a throw in the handler\n");
#endif
  wait_for_hook();
#if defined(VTR_INTERRUPT_HOOK_THROW)
  vtr::platform::print("interrupt hook fatal FAILED: no panic\n");
  return 1;
#else
  bool ok = hook_case();
  ok = backtrace_case() && ok;
  ok = other_line_case() && ok;
#if defined(__x86_64__)
  ok = sse_case() && ok;
#endif
#if defined(__riscv)
  std::size_t untouched = 0;
  while (untouched < trap_stack_bytes && trap_stack_bottom()[untouched] == paint) {
    ++untouched;
  }
  vtr::platform::print("interrupt hook trap stack: %u of %u bytes used\n",
                       static_cast<unsigned>(trap_stack_bytes - untouched),
                       static_cast<unsigned>(trap_stack_bytes));
  ok = ok && untouched > trap_stack_bytes / 2; // the hook's backtrace ran elsewhere
#endif
  vtr::platform::print("interrupt hook %s\n", ok ? "done" : "FAILED");
  return ok ? 0 : 1;
#endif
}

} // namespace

int vtr::platform::app_main() noexcept { return run_cases(); }
