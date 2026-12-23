// A stack that a call runs on and that is searched afterwards: whether code that handles a
// secret left a copy of it behind.
//
// It is evidence, not a guarantee. Whether a register is spilled is the compiler's choice,
// so a search speaks only for the compiler and level it ran with, and for the inputs given.
// Run each operation on a stack of its own: the next one's frames cover what the last left.
// A test's mutant leaves the whole wipe out, not a part of it, for the same reason.
//
// VTR_TESTING_OWN_STACK is defined where it works: Linux, without a sanitizer (those keep
// locals elsewhere). A test that uses it is compiled only then.
#pragma once

#if defined(__linux__) && !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
#define VTR_TESTING_OWN_STACK 1
#endif
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) ||                         \
    __has_feature(memory_sanitizer)
#undef VTR_TESTING_OWN_STACK
#endif
#endif

#if defined(VTR_TESTING_OWN_STACK)

#include <algorithm>
#include <cstddef>
#include <span>
#include <ucontext.h>
#include <vector>

namespace vtr::testing {

// 256 KiB, all zero until `run`.
class own_stack {
public:
  // Calls work() on this stack. It must return: an exception that leaves it ends the
  // program, so a test keeps its REQUIREs outside. One thread at a time.
  template <class F>
  void run(F& work) {
    ucontext_t inside;
    getcontext(&inside);
    inside.uc_stack.ss_sp = memory_.data();
    inside.uc_stack.ss_size = memory_.size();
    inside.uc_link = &outside_;
    current_ = [](void* w) noexcept { (*static_cast<F*>(w))(); };
    argument_ = &work;
    makecontext(&inside, &enter, 0);
    swapcontext(&outside_, &inside);
  }

  // Whether these octets lie anywhere on the stack, at any alignment.
  [[nodiscard]] bool holds(std::span<const std::byte> secret) const {
    return std::search(memory_.begin(), memory_.end(), secret.begin(), secret.end()) !=
           memory_.end();
  }
  // The same for an object's octets as they lie in memory.
  template <class T>
  [[nodiscard]] bool holds_object(const T& secret) const {
    return holds(std::as_bytes(std::span(&secret, 1)));
  }

private:
  // Leaving the stack takes frames of its own, at its top. The gap keeps work's frames below
  // them, or they would cover what a shallow call left.
  [[gnu::noinline]] static void enter() noexcept {
    volatile std::byte gap[2048];
    gap[0] = std::byte{0};
    current_(argument_);
    (void)gap[0]; // still there: the call above is no tail call
  }

  static inline void (*current_)(void*) noexcept = nullptr; // set by run for its trampoline
  static inline void* argument_ = nullptr;
  ucontext_t outside_{};
  std::vector<std::byte> memory_ = std::vector<std::byte>(256 * 1024);
};

} // namespace vtr::testing

#endif
