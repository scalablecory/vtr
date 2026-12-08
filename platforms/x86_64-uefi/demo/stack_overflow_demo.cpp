// Verifies the stack guard: unbounded recursion must hit the unmapped page below the main
// stack and end in a diagnosed failure exit (#DF on its own IST stack), not a triple fault
// (QEMU would reset and the run would time out) or a write over .bss.
#include <vtr/platform/platform.hpp>

namespace {
volatile unsigned limit = ~0u; // never reached; the compiler cannot know that

[[gnu::noinline]] unsigned recurse(unsigned depth) noexcept {
  volatile unsigned char frame[512];
  frame[0] = static_cast<unsigned char>(depth);
  if (depth == limit)
    return 0;
  // Not a tail call: the result is used after the call returns.
  return recurse(depth + 1) + frame[0];
}
} // namespace

int vtr::platform::app_main() noexcept {
  std::uint64_t rsp = 0;
  asm volatile("mov %%rsp, %0" : "=r"(rsp));
  platform::print("about to overflow the stack from rsp 0x%llx\n",
                  static_cast<unsigned long long>(rsp));
  return static_cast<int>(recurse(0));
}
