// The Arm EHABI's end of a cleanup (abi.hpp): each core's stack of exceptions whose
// cleanup landing pad is running, pushed by the personality routine as it installs the
// pad and popped by `__cxa_end_cleanup` at the pad's end, which resumes the unwind. A
// stack, not one slot: a cleanup may throw and catch another exception, whose own
// cleanups push and pop above it.
//
// `_Unwind_Resume` starts from its caller, here `__cxa_end_cleanup`, and walks up to the
// frame whose cleanup was installed (the unwinder kept its stack pointer in the control
// block: ehabi_raise.hpp), so this frame needs nothing of its caller. A full stack
// (`begin_cleanup` false) fails the install, and with it the unwind.
#include <array>
#include <cstddef>

#include <vtr/core/panic.hpp>
#include <vtr/cxxabi/detail/active_state.hpp>

#ifndef VTR_ALLOC_MAX_CPUS
#define VTR_ALLOC_MAX_CPUS 1
#endif

namespace vtr::cxxabi {

namespace {

constinit std::array<caught_stack, VTR_ALLOC_MAX_CPUS> cleanups{};

caught_stack& this_core_cleanups() noexcept { return cleanups[active_core_state().core]; }

} // namespace

bool begin_cleanup(unwind::exception_header* header) noexcept {
  return this_core_cleanups().push(header);
}

} // namespace vtr::cxxabi

namespace __cxxabiv1 {

extern "C" void __cxa_end_cleanup() {
  vtr::cxxabi::caught_stack& stack = vtr::cxxabi::this_core_cleanups();
  vtr::unwind::exception_header* header = stack.top();
  if (header == nullptr) {
    vtr::panic("__cxa_end_cleanup with no cleanup in progress");
  }
  stack.pop();
  _Unwind_Resume(header);
}

} // namespace __cxxabiv1
