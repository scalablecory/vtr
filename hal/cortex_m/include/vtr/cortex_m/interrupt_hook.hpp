// An image's own code inside an exception handler, for device tests and latency
// measurement: VTR_CORTEX_M_INTERRUPT_HOOK(exception, function), written once at
// namespace scope in one of the image's files, runs `function` (a `void() noexcept`) each
// time exception number `exception` is taken (ARMv8-M ARM B3.30: `systick_exception`, 15,
// or 16 + n for external interrupt n).
//
// An external interrupt then gets the HAL's own handling (cortex_m.hpp: the time base,
// the deadline, the interrupt lines), so the hook observes and the HAL acknowledges; a
// line the HAL does not own is counted in `interrupts_taken().spurious` after the hook,
// which clears its source. NMI, SVCall, DebugMonitor, PendSV and SysTick, which the HAL
// reports as unexpected, are the hook's alone: its return ends the exception, so it
// clears the source (SysTick: stops the counter or lets it reload). The faults (3 to 7)
// cannot be hooked: they are reported on a stack of their own.
//
// Pay for use: the board's vector table names `vtr_cm_route_system` and
// `vtr_cm_route_irq`, weak aliases of the HAL's `vtr_cm_unexpected` and `vtr_cm_irq`. An
// image that does not use the macro links the aliases, with the same table and code; the
// macro defines both routes instead, which read IPSR, run the hook and call the handler.
// One hook per image: a second definition is a link error.
//
// The context: Handler mode, the main stack (MSP; the stack the exception entry pushed
// its frame to), at the lowest priority (nothing nests). The images are soft-float, so
// the hardware's stacked frame is the whole state the hook may change. The hook is
// `noexcept`: an exception that reaches it ends in std::terminate. A backtrace from it
// crosses the exception frame into the interrupted code (`vtr_unwind_exception_frame`,
// libraries/core/unwind's EHABI backtrace).
#pragma once

#include <cstdint>
#include <vtr/cortex_m/cortex_m.hpp>

namespace vtr::cortex_m {

// The SysTick exception's number.
inline constexpr unsigned systick_exception = 15;

// The exception being handled (IPSR's exception number), 0 in Thread mode.
inline unsigned active_exception() noexcept {
  std::uint32_t ipsr;
  asm volatile("mrs %0, ipsr" : "=r"(ipsr));
  return ipsr & 0x1ffu;
}

// The routes the macro defines: `Hook` on `Exception`, then (or else) the HAL's handler.
// Inlined into them, so the hook's caller is the route the vector table names, whose lr
// is the EXC_RETURN value.
template <unsigned Exception, auto Hook>
[[gnu::always_inline]] inline void route_system_with_hook() noexcept {
  static_assert(Exception == 2 || (Exception >= 11 && Exception != 13),
                "a hookable exception: NMI, SVCall, DebugMonitor, PendSV, SysTick or an IRQ");
  static_assert(noexcept(Hook()), "an interrupt hook is noexcept");
  if constexpr (Exception < 16) {
    if (active_exception() == Exception) {
      Hook();
      return;
    }
  }
  vtr_cm_unexpected();
}
template <unsigned Exception, auto Hook>
[[gnu::always_inline]] inline void route_irq_with_hook() noexcept {
  if constexpr (Exception >= 16) {
    if (active_exception() == Exception)
      Hook();
  }
  vtr_cm_irq();
}

} // namespace vtr::cortex_m

// Defines the image's two exception routes (the header comment).
#define VTR_CORTEX_M_INTERRUPT_HOOK(exception, function)                                           \
  extern "C" void vtr_cm_route_system() noexcept {                                                 \
    ::vtr::cortex_m::route_system_with_hook<(exception), (function)>();                            \
  }                                                                                                \
  extern "C" void vtr_cm_route_irq() noexcept {                                                    \
    ::vtr::cortex_m::route_irq_with_hook<(exception), (function)>();                               \
  }
