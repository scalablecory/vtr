// Fatal-error path for broken invariants (decision 0096 item 4). Never returns.
#pragma once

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

#if VTR_ASYNC_FRAMES && !defined(_WIN32)
// Prints the coroutine running on this core and those that wait for it (decision 0107 item 4):
// throw-trace's, in a program linked with its capture; called by a hosted panic and by an image
// platform's panic handler.
extern "C" [[gnu::weak]] void vtr_panic_async_trace() noexcept;
#endif

namespace vtr {

#ifdef _WIN32
// Asked before a panic prints: false when the panic is to abort without printing, because the hook
// has printed the message, or because printing would never end: standard error is a console that
// takes nothing (decision 0214). Null prints always. Called on the panicking thread, which may hold
// any lock, and by several threads at once if several panic; it takes no lock and allocates
// nothing. Set and read atomically.
using panic_hook_function = bool (*)(const char* message, const char* file, unsigned line) noexcept;
inline constinit panic_hook_function panic_hook = nullptr;

namespace detail {
// Ends the process with the message in this frame, where a dump of the stacks has it.
[[noreturn, gnu::noinline, gnu::cold]] inline void abort_unprinted(const char* message) noexcept {
  volatile char kept[256] = "vtr panic: "; // volatile, or the compiler drops the unread copy
  for (unsigned at = 11; at < sizeof kept - 1 && *message != '\0'; ++at)
    kept[at] = *message++;
  std::abort();
}
} // namespace detail
#endif

// `file` and `line` are the caller's. No std::source_location, whose function name nobody prints:
// the name of a member of a template is hundreds of bytes in an image, for each place that asserts.
[[noreturn]] inline void panic(const char* message, const char* file = __builtin_FILE(),
                               unsigned line = __builtin_LINE()) noexcept {
#ifdef _WIN32
  if (const auto hook = __atomic_load_n(&panic_hook, __ATOMIC_ACQUIRE);
      hook != nullptr && !hook(message, file, line))
    detail::abort_unprinted(message);
#endif
#if __STDC_HOSTED__
  std::fprintf(stderr, "vtr panic: %s (%s:%u)\n", message, file, line);
#if VTR_ASYNC_FRAMES && !defined(_WIN32)
  if (vtr_panic_async_trace != nullptr)
    vtr_panic_async_trace();
#endif
  std::fflush(stderr);
  std::abort();
#else
  vtr_panic_handler(message, file, line);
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
