// An image's own code inside an interrupt handler, for device tests and latency
// measurement: VTR_RISCV_INTERRUPT_HOOK(cause, function), written once at namespace scope
// in one of the image's files, runs `function` (a `void() noexcept`) each time an
// interrupt with mcause `cause` is taken (bit 31 set: `machine_timer_cause` is the
// machine timer's), and then the HAL's own handling of it: for the machine software,
// timer and external interrupts (codes 3, 7 and 11) the hook observes and the HAL
// acknowledges. Any other interrupt is the image's alone: the HAL, which would count it
// spurious and disable it in mie, is not called, and the hook clears its source.
// Exceptions cannot be hooked: the HAL reports them.
//
// Pay for use: the trap entry (src/machine.cpp) calls `vtr_rv_route`, a weak alias of the
// HAL's handler, `vtr_rv_trap`. An image that does not use the macro links the alias, with
// the same code as a direct call; the macro defines `vtr_rv_route` instead, which reads
// mcause, runs the hook and calls the handler. One hook per image: a second definition
// is a link error.
//
// The context: the hart, interrupts masked (mstatus.MIE clear). Every trap runs on the
// HAL's trap stack, 2 KiB, too small for ordinary code (a backtrace alone fills it), so
// the route runs the hook on the interrupted stack (`vtr_rv_call_on_interrupted_stack`):
// a thread's stack, as an interrupt never interrupts a trap. A fault in the hook is taken
// on the trap stack and reported as any other. The entry saves the caller-saved
// registers; the image has no floating point. The hook is `noexcept`: an exception that
// reaches it ends in std::terminate. A backtrace from it goes on into the interrupted code
// in an image that links `vtr_interrupted_frames` (src/interrupted_frames.cpp), as each
// call of vtr::platform::print_trace does, and ends at the stack switch in any other.
#pragma once

#include <cstdint>

namespace vtr::riscv {

// mcause of the machine timer interrupt (privileged architecture 3.1.15).
inline constexpr std::uint32_t machine_timer_cause = 0x80000007u;

extern "C" void vtr_rv_trap(const std::uint32_t* saved) noexcept;
// Calls `hook` on the interrupted stack (src/machine.cpp); only from a route, in a trap.
extern "C" void vtr_rv_call_on_interrupted_stack(void (*hook)() noexcept) noexcept;

// Whether the HAL handles the interrupt with mcause `cause` (the header comment).
constexpr bool handled_by_machine(std::uint32_t cause) noexcept {
  const std::uint32_t code = cause & 0x7fffffffu;
  return code == 3 || code == 7 || code == 11;
}

// The route the macro defines: `Hook` on `Cause`, then the HAL's handler. Inlined into
// it, so the hook's caller is the stack switch the route called.
template <std::uint32_t Cause, auto Hook>
[[gnu::always_inline]] inline void route_with_hook(const std::uint32_t* saved) noexcept {
  static_assert((Cause & 0x80000000u) != 0, "an interrupt's mcause (bit 31 set)");
  static_assert(noexcept(Hook()), "an interrupt hook is noexcept");
  unsigned long cause; // a register's width, also where a 64-bit host parses this
  asm volatile("csrr %0, mcause" : "=r"(cause));
  if (cause == Cause) {
    vtr_rv_call_on_interrupted_stack(Hook);
    if constexpr (!handled_by_machine(Cause))
      return;
  }
  vtr_rv_trap(saved);
}

} // namespace vtr::riscv

// Defines the image's trap route (the header comment).
#define VTR_RISCV_INTERRUPT_HOOK(cause, function)                                                  \
  extern "C" void vtr_rv_route(const std::uint32_t* saved) noexcept {                              \
    ::vtr::riscv::route_with_hook<(cause), (function)>(saved);                                     \
  }
