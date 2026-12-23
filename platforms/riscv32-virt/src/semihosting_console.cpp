// The console of a board whose UART this platform has no driver for: each character through
// semihosting (SYS_WRITEC), which the image's exit needs anyway. The host has the character
// when the call returns, so nothing waits and the exit loses none. With no semihosting host
// the first character traps as a breakpoint.
#include <vtr/riscv/console_hook.hpp>

namespace {
// Not inlined: the sequence stays within one page, as the RISC-V semihosting specification
// (1.0, 2.1) requires, and uncompressed.
[[gnu::noinline]] void put(char c) noexcept {
  register unsigned long a0 asm("a0") = 0x03;
  register const char* a1 asm("a1") = &c;
  asm volatile(".option push\n\t"
               ".option norvc\n\t"
               ".balign 16\n\t"
               "slli zero, zero, 0x1f\n\t"
               "ebreak\n\t"
               "srai zero, zero, 7\n\t"
               ".option pop"
               : "+r"(a0)
               : "r"(a1)
               : "memory");
}
} // namespace

VTR_RISCV_CONSOLE(put)
