// An image's own code inside an interrupt handler (each no-OS HAL's interrupt_hook.hpp),
// booted under QEMU on x86-64, AArch64 (UEFI and kernel), RV32 and Cortex-M. The image
// hooks a timer interrupt and raises it: on x86-64, AArch64 and RV32 the machine's own
// timer, armed by the idle source's wait (the IDT's timer vector, the IRQ vector, the
// machine timer cause); on Cortex-M SysTick, which the HAL has no use for, armed here,
// with the image spinning until it fires. Cases, each printing a line the QEMU test
// expects:
// - hook: the hook runs, inside the handler (x86-64: interrupts masked; AArch64: on
//   SP_EL1; RV32: mstatus.MIE clear and mcause the timer's; Cortex-M: IPSR is SysTick);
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
// std::terminate.
#include <cstddef>
#include <cstdint>

#include <vtr/platform/platform.hpp>
#include <vtr/unwind/abi.hpp>

#if defined(__x86_64__)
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
bool running_in_handler() noexcept {
  return vtr::cortex_m::active_exception() == vtr::cortex_m::systick_exception;
}
// SysTick (ARMv8-M ARM B11.1): control and status, reload value, current value.
volatile std::uint32_t& syst(std::uintptr_t at) noexcept {
  return *reinterpret_cast<volatile std::uint32_t*>(at); // NOLINT(performance-no-int-to-ptr)
}
constexpr std::uintptr_t syst_csr = 0xe000e010, syst_rvr = 0xe000e014, syst_cvr = 0xe000e018;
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
#if defined(__arm__)
  syst(syst_csr) = 0; // one shot: stop the counter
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
VTR_CORTEX_M_INTERRUPT_HOOK(vtr::cortex_m::systick_exception, &on_interrupt)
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
#if defined(__arm__)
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

int run_cases() {
#if defined(__riscv)
  for (std::size_t i = 0; i < trap_stack_bytes; ++i) {
    trap_stack_bottom()[i] = paint;
  }
#endif
#if defined(VTR_INTERRUPT_HOOK_THROW)
  vtr::platform::print("interrupt hook fatal: a throw in the handler\n");
#endif
  wait_for_hook();
#if defined(VTR_INTERRUPT_HOOK_THROW)
  vtr::platform::print("interrupt hook fatal FAILED: no panic\n");
  return 1;
#else
  bool ok = hook_case();
  ok = backtrace_case() && ok;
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
