// The Arm EHABI's end of a cleanup (abi.hpp): each core's list of exceptions whose
// cleanup landing pad is running, linked through the word of their control blocks that the
// EHABI gives a personality routine for a cleanup (IHI 0038, 7.2: `cleanup_cache`), which
// a foreign exception has too. The personality routine adds one as it installs the pad, and
// `__cxa_end_cleanup` takes it off at the pad's end and resumes the unwind. A list, not one
// place: a cleanup may throw and catch another exception, whose own cleanups come and go
// above it.
//
// `_Unwind_Resume` starts from its caller, here `__cxa_end_cleanup`, and walks up to the
// frame whose cleanup was installed (the unwinder kept its stack pointer in the control
// block: ehabi_raise.hpp), so this frame needs nothing of its caller.
#include <array>
#include <cstddef>
#include <cstdint>

#include <vtr/core/panic.hpp>
#include <vtr/cxxabi/abi.hpp>

#ifndef VTR_ALLOC_MAX_CPUS
#define VTR_ALLOC_MAX_CPUS 1
#endif

namespace vtr::cxxabi {

namespace {

// The innermost of each core's.
constinit std::array<unwind::exception_header*, VTR_ALLOC_MAX_CPUS> cleanups{};

// Where `header` keeps the one whose cleanup it was thrown in.
std::uintptr_t& below(unwind::exception_header* header) noexcept {
  return header->cleanup_cache.bitpattern[0];
}

} // namespace

void begin_cleanup(unwind::exception_header* header) noexcept {
  unwind::exception_header*& innermost_cleanup = cleanups[this_core_state().core];
  below(header) = reinterpret_cast<std::uintptr_t>(innermost_cleanup);
  innermost_cleanup = header;
}

} // namespace vtr::cxxabi

namespace __cxxabiv1 {

extern "C" void __cxa_end_cleanup() {
  using vtr::unwind::exception_header;
  exception_header*& innermost_cleanup = vtr::cxxabi::cleanups[vtr::cxxabi::this_core_state().core];
  exception_header* const header = innermost_cleanup;
  if (header == nullptr) {
    vtr::panic("__cxa_end_cleanup with no cleanup in progress");
  }
  innermost_cleanup = reinterpret_cast<exception_header*>(vtr::cxxabi::below(header)); // NOLINT
  _Unwind_Resume(header);
}

} // namespace __cxxabiv1
