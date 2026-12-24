// A page of registers that does not take what is written to it, for the transport's tests:
// each byte reads `value`, all ones as a device that has left the bus. Memory cannot do that
// by itself, so the page is protected, and an access that faults runs as one single step
// (x86-64 only), after which the page is set back. With `answers_after` the device comes
// back after that many accesses, and its registers then read 0, as after a reset.
#pragma once

#if defined(__x86_64__)
#define VTR_VIRTIO_DEAF_PAGE 1

#include <csignal>
#include <cstddef>
#include <cstring>
#include <sys/mman.h>
#include <ucontext.h>
#include <vtr/testing/testing.hpp>

namespace vtr::virtio::testing {

class deaf_page {
public:
  static constexpr std::size_t bytes = 4096;
  static constexpr unsigned never = ~0u;

  // `page` is `bytes` long and as aligned; its contents are lost. One object at a time.
  explicit deaf_page(void* page, unsigned char value, unsigned answers_after = never) {
    REQUIRE(page_ == nullptr);
    page_ = page;
    value_ = value;
    left_ = answers_after;
    struct sigaction on{};
    on.sa_flags = SA_SIGINFO;
    on.sa_sigaction = &fault;
    REQUIRE(::sigaction(SIGSEGV, &on, &old_fault_) == 0);
    on.sa_sigaction = &stepped;
    REQUIRE(::sigaction(SIGTRAP, &on, &old_step_) == 0);
    set_back();
  }
  ~deaf_page() {
    ::mprotect(page_, bytes, PROT_READ | PROT_WRITE);
    ::sigaction(SIGSEGV, &old_fault_, nullptr);
    ::sigaction(SIGTRAP, &old_step_, nullptr);
    page_ = nullptr;
  }
  deaf_page(const deaf_page&) = delete;
  deaf_page& operator=(const deaf_page&) = delete;

private:
  static constexpr greg_t trap_flag = 0x100; // RFLAGS.TF: a SIGTRAP after one instruction

  // Every byte `value_` again. Reads fault only when they are counted.
  static void set_back() noexcept {
    std::memset(page_, value_, bytes);
    ::mprotect(page_, bytes, left_ == never ? PROT_READ : PROT_NONE);
  }
  static void fault(int, siginfo_t* info, void* context) noexcept {
    const auto* at = static_cast<const std::byte*>(info->si_addr);
    const auto* page = static_cast<const std::byte*>(page_);
    if (at < page || at >= page + bytes) {
      ::signal(SIGSEGV, SIG_DFL); // another fault: it happens again, and ends the test
      return;
    }
    ::mprotect(page_, bytes, PROT_READ | PROT_WRITE);
    static_cast<ucontext_t*>(context)->uc_mcontext.gregs[REG_EFL] |= trap_flag;
  }
  static void stepped(int, siginfo_t*, void* context) noexcept {
    static_cast<ucontext_t*>(context)->uc_mcontext.gregs[REG_EFL] &= ~trap_flag;
    if (left_ == never || --left_ != 0)
      set_back();
    else
      std::memset(page_, 0, bytes); // it answers
  }

  static inline void* page_ = nullptr;
  static inline unsigned char value_ = 0;
  static inline unsigned left_ = never; // accesses until the device answers
  struct sigaction old_fault_{}, old_step_{};
};

} // namespace vtr::virtio::testing
#endif
