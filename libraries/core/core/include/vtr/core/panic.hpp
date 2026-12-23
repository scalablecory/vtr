// Fatal-error path for broken invariants (decision 0096 item 4). Never returns.
#pragma once

#include <source_location>

// Clang before 22.1.7 can compile a handler called from a coroutine wrongly on Windows, with
// no warning: the handler reads garbage (llvm/llvm-project#186728). vtr's own Windows
// toolchain, cmake/toolchains/windows-x86_64.cmake, cures it with a compiler plugin and
// defines VTR_CATCH_ON_STACK. Define it yourself only if no coroutine of the program calls,
// itself or through a library, a function that catches a named exception.
#if defined(_WIN32) && defined(__clang__) && !defined(VTR_CATCH_ON_STACK)
#if __clang_major__ * 10000 + __clang_minor__ * 100 + __clang_patchlevel__ < 220107
#error                                                                                             \
    "Clang before 22.1.7 miscompiles exception handlers in coroutines on Windows: use Clang 22.1.7 or vtr's toolchain file windows-x86_64.cmake, or see vtr/core/panic.hpp"
#endif
#endif

#if __STDC_HOSTED__
#include <cstdio>
#include <cstdlib>
#else
// Supplied by the platform (serial message, then halt or QEMU exit).
extern "C" [[noreturn]] void vtr_panic_handler(const char* message, const char* file,
                                               unsigned line) noexcept;
#endif

namespace vtr {

[[noreturn]] inline void
panic(const char* message, std::source_location loc = std::source_location::current()) noexcept {
#if __STDC_HOSTED__
  std::fprintf(stderr, "vtr panic: %s (%s:%u)\n", message, loc.file_name(),
               static_cast<unsigned>(loc.line()));
  std::fflush(stderr);
  std::abort();
#else
  vtr_panic_handler(message, loc.file_name(), static_cast<unsigned>(loc.line()));
#endif
}

} // namespace vtr

// Checked in every build: these guard memory safety, not just debugging.
#define VTR_ASSERT(...)                                                                            \
  ((__VA_ARGS__) ? static_cast<void>(0) : ::vtr::panic("assertion failed: " #__VA_ARGS__))

// Checked only when VTR_DEBUG_CHECKS is defined (expensive invariant checks).
#ifdef VTR_DEBUG_CHECKS
#define VTR_DEBUG_ASSERT(...) VTR_ASSERT(__VA_ARGS__)
#else
#define VTR_DEBUG_ASSERT(...) static_cast<void>(0)
#endif
