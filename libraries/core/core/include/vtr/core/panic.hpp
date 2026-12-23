// Fatal-error path for broken invariants (decision 0096 item 4). Never returns.
#pragma once

#include <source_location>

// Clang can compile coroutines wrongly on Windows, with no warning, in two ways:
//  - before 22.1.7, a handler called from a coroutine can read garbage
//    (llvm/llvm-project#186728);
//  - a coroutine can return garbage to its caller, or what a freed frame holds, unless Clang
//    optimizes and inlines its get_return_object. We know of no version without this one.
// vtr's own Windows toolchain, cmake/toolchains/windows-x86_64.cmake, cures both with a
// compiler plugin for Clang 20 and defines VTR_CATCH_ON_STACK. To use another Clang, define
// it yourself: you then answer for both, in vtr's coroutines and your own.
#if defined(_WIN32) && defined(__clang__) && !defined(VTR_CATCH_ON_STACK)
#error "Clang can miscompile coroutines on Windows: see vtr/core/panic.hpp"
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
