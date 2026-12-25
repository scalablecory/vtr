// An image's own code inside an exception handler, for device tests and latency
// measurement: VTR_AARCH64_INTERRUPT_HOOK(kind, function), written once at namespace
// scope in one of the image's files, runs `function` (a `void() noexcept`) each time the
// exception vector `kind` is taken, and then the HAL's own handling of it.
//
// `kind` is the vector's index in the table (Arm ARM D1.10.2): 4 x group + type, the
// group 0 for the current EL on SP_EL0 (where the image runs: `irq_vector` is its IRQ), 1
// on SP_EL1 (inside a handler: fatal), 2 and 3 for a lower EL; the type 0 synchronous, 1
// IRQ, 2 FIQ, 3 SError. The vector is the unit: every IRQ shares one, so a hook on
// `irq_vector` runs for the timer, each device and the doorbell, before the interrupt
// controller is acknowledged; a hook that cares which reads the device's own status (the
// generic timer's ISTATUS, `cpu::timer_istatus`). The hook observes; the HAL acknowledges.
//
// Pay for use: the vectors (src/vectors.cpp) call `vtr_a64_route`, a weak alias of the
// HAL's handler, `vtr_a64_exception`. An image that does not use the macro links the
// alias, with the same code as a direct call; the macro defines `vtr_a64_route` instead,
// which tests the kind, runs the hook and calls the handler. One hook per image: a second
// definition is a link error.
//
// The context: the core that took the exception, interrupts masked, the exception stack
// (SP_EL1, `exception_stack_bytes`). The vectors save every general and SIMD register and
// reset FPCR, so the hook is ordinary compiled code. It is `noexcept`: an exception that
// reaches it ends in std::terminate. A backtrace from it goes on into the interrupted code
// in an image that links `vtr_interrupted_frames` (src/interrupted_frames.cpp), as each
// call of vtr::platform::print_trace does, and ends at the vectors' entry in any other.
#pragma once

#include <cstdint>
#include <vtr/aarch64/aarch64.hpp>

namespace vtr::aarch64 {

// The IRQ vector of the image's own EL on SP_EL0.
inline constexpr unsigned irq_vector = 1;

namespace detail {
extern "C" void vtr_a64_exception(exception_frame* f, std::uint64_t kind) noexcept;
} // namespace detail

// The route the macro defines: `Hook` on `Kind`, then the HAL's handler. Inlined into
// it, so the hook's caller is the route the vectors called.
template <unsigned Kind, auto Hook>
[[gnu::always_inline]] inline void route_with_hook(exception_frame* frame,
                                                   std::uint64_t kind) noexcept {
  static_assert(Kind < 16, "a vector of the table");
  static_assert(noexcept(Hook()), "an interrupt hook is noexcept");
  if (kind == Kind)
    Hook();
  detail::vtr_a64_exception(frame, kind);
}

} // namespace vtr::aarch64

// Defines the image's exception route (the header comment).
#define VTR_AARCH64_INTERRUPT_HOOK(kind, function)                                                 \
  extern "C" void vtr_a64_route(::vtr::aarch64::exception_frame* frame,                            \
                                std::uint64_t vector_kind) noexcept {                              \
    ::vtr::aarch64::route_with_hook<(kind), (function)>(frame, vector_kind);                       \
  }
