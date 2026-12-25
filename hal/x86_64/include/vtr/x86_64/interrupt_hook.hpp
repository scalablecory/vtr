// An image's own code inside an interrupt handler, for device tests and latency
// measurement: VTR_X86_64_INTERRUPT_HOOK(vector, function), written once at namespace
// scope in one of the image's files, runs `function` (a `void() noexcept`) each time
// `vector` (an IDT vector, 0 to 255) is taken, and then the HAL's own handling of it (the
// local APIC's EOI, the counters, the interrupt sink): the hook observes an interrupt, it
// does not acknowledge it.
//
// Pay for use: the interrupt stubs (src/isr.cpp) call `vtr_isr_route`, a weak alias of
// the HAL's dispatch, `vtr_isr_dispatch`. An image that does not use the macro links the
// alias, with the same code as a direct call; the macro defines `vtr_isr_route` instead,
// which tests the vector, runs the hook and calls the dispatch. One hook per image: a
// second definition is a link error.
//
// The context: the core that took the interrupt, interrupts masked, the interrupted
// stack (an exception with an IST stack: that stack). The stubs save only the general
// registers, so the route saves the x87, MMX and SSE state around the hook (FXSAVE64, 512
// bytes of stack) and runs it with the default MXCSR and x87 control word: the hook is
// ordinary compiled code. AVX state is not saved; the images are built for the baseline
// x86-64 instruction set, which has none. The hook is `noexcept`: an exception that
// reaches it ends in std::terminate. A backtrace from it goes on into the interrupted code
// in an image that links `vtr_interrupted_frames` (src/interrupted_frames.cpp), as each
// call of vtr::platform::print_trace does, and ends at the stub in any other.
#pragma once

#include <vtr/x86_64/vectors.hpp>

namespace vtr::x86_64 {

namespace detail {
extern "C" void vtr_isr_dispatch(interrupt_frame* f) noexcept;
} // namespace detail

// The route the macro defines: `Hook` on `Vector`, then the HAL's dispatch. Inlined into
// it, so the hook's caller is the route the stub called.
template <unsigned Vector, auto Hook>
[[gnu::always_inline]] inline void route_with_hook(detail::interrupt_frame* frame) noexcept {
  static_assert(Vector < 256, "an IDT vector");
  static_assert(noexcept(Hook()), "an interrupt hook is noexcept");
  if (frame->vector == Vector) {
    alignas(16) unsigned char fpu[512];
    constexpr unsigned default_mxcsr = 0x1f80; // every exception masked, round to nearest
    asm volatile("fxsave64 %0\n\tfninit\n\tldmxcsr %1" : "=m"(fpu) : "m"(default_mxcsr));
    Hook();
    asm volatile("fxrstor64 %0" ::"m"(fpu));
  }
  detail::vtr_isr_dispatch(frame);
}

} // namespace vtr::x86_64

// Defines the image's interrupt route (the header comment).
#define VTR_X86_64_INTERRUPT_HOOK(vector, function)                                                \
  extern "C" void vtr_isr_route(::vtr::x86_64::detail::interrupt_frame* frame) noexcept {          \
    ::vtr::x86_64::route_with_hook<(vector), (function)>(frame);                                   \
  }
