// What the freestanding image needs from its platform: the C memory functions (and the
// ARM EABI's __aeabi_ names GCC calls for them), panic and terminate. No heap, no
// coroutine frames: the firmware is a polled loop over objects in .bss. (The same
// functions as platforms/mps2-an505's runtime, without its system pages.)
#include <cstddef>
#include <cstdint>

extern "C" {

void* memcpy(void* dst, const void* src, std::size_t n) noexcept {
  auto* d = static_cast<unsigned char*>(dst);
  const auto* s = static_cast<const unsigned char*>(src);
  while (n--)
    *d++ = *s++;
  return dst;
}
void* memmove(void* dst, const void* src, std::size_t n) noexcept {
  auto* d = static_cast<unsigned char*>(dst);
  const auto* s = static_cast<const unsigned char*>(src);
  if (d < s || d >= s + n) {
    while (n--)
      *d++ = *s++;
  } else {
    while (n--)
      d[n] = s[n];
  }
  return dst;
}
void* memset(void* dst, int c, std::size_t n) noexcept {
  auto* d = static_cast<unsigned char*>(dst);
  while (n--)
    *d++ = static_cast<unsigned char>(c);
  return dst;
}
int memcmp(const void* a, const void* b, std::size_t n) noexcept {
  const auto* x = static_cast<const unsigned char*>(a);
  const auto* y = static_cast<const unsigned char*>(b);
  for (std::size_t i = 0; i < n; ++i)
    if (x[i] != y[i])
      return x[i] < y[i] ? -1 : 1;
  return 0;
}
// std::string_view::find (the NMEA field parsers) calls it.
// Mirrored in platforms/mps2-an505/src/runtime.cpp: change both.
// Mirrored in platforms/riscv32-virt/src/runtime.cpp: change both.
// Mirrored in platforms/uefi-common/src/runtime.cpp: change both.
void* memchr(const void* p, int c, std::size_t n) noexcept {
  const auto* s = static_cast<const unsigned char*>(p);
  for (std::size_t i = 0; i < n; ++i)
    if (s[i] == static_cast<unsigned char>(c))
      return const_cast<unsigned char*>(s + i);
  return nullptr;
}
std::size_t strlen(const char* s) noexcept {
  std::size_t n = 0;
  while (s[n])
    ++n;
  return n;
}

// ARM run-time ABI (IHI 0043, 4.3.4). Note __aeabi_memset's argument order: destination,
// size, value.
void __aeabi_memcpy(void* d, const void* s, std::size_t n) noexcept { memcpy(d, s, n); }
void __aeabi_memcpy4(void* d, const void* s, std::size_t n) noexcept { memcpy(d, s, n); }
void __aeabi_memcpy8(void* d, const void* s, std::size_t n) noexcept { memcpy(d, s, n); }
void __aeabi_memmove(void* d, const void* s, std::size_t n) noexcept { memmove(d, s, n); }
void __aeabi_memmove4(void* d, const void* s, std::size_t n) noexcept { memmove(d, s, n); }
void __aeabi_memmove8(void* d, const void* s, std::size_t n) noexcept { memmove(d, s, n); }
void __aeabi_memset(void* d, std::size_t n, int c) noexcept { memset(d, c, n); }
void __aeabi_memset4(void* d, std::size_t n, int c) noexcept { memset(d, c, n); }
void __aeabi_memset8(void* d, std::size_t n, int c) noexcept { memset(d, c, n); }
void __aeabi_memclr(void* d, std::size_t n) noexcept { memset(d, 0, n); }
void __aeabi_memclr4(void* d, std::size_t n) noexcept { memset(d, 0, n); }
void __aeabi_memclr8(void* d, std::size_t n) noexcept { memset(d, 0, n); }

[[noreturn]] void vtr_panic_handler(const char*, const char*, unsigned) noexcept {
  // Interrupts off and the core held: the debugger (SWD from the Pi) reads the cause from
  // the stack. The watchdog that turns this into a reset is item F5's.
  asm volatile("cpsid i" ::: "memory");
  for (;;)
    asm volatile("wfi");
}

[[noreturn]] void __cxa_pure_virtual() { vtr_panic_handler("pure virtual call", "", 0); }
// The EHABI personality routines (IHI 0038, 6.3): -funwind-tables makes every index entry
// name one, so the image defines them and libgcc's unwinder is never linked (decision
// 0096 item 2). Weak: an image that links the unwinder (libraries/core/unwind's
// src/ehabi_abi.cpp, pulled in by a throw) gets its routines; in any other no unwinder
// calls them, so a call is a panic. Mirrored in platforms/mps2-an505/src/runtime.cpp:
// change both.
[[noreturn, gnu::weak]] int __aeabi_unwind_cpp_pr0(int, void*, void*) noexcept {
  vtr_panic_handler("EHABI personality routine called", "", 0);
}
[[noreturn, gnu::weak]] int __aeabi_unwind_cpp_pr1(int, void*, void*) noexcept {
  vtr_panic_handler("EHABI personality routine called", "", 0);
}
[[noreturn, gnu::weak]] int __aeabi_unwind_cpp_pr2(int, void*, void*) noexcept {
  vtr_panic_handler("EHABI personality routine called", "", 0);
}
}

// The text of throw_trace::print (libraries/core/throw-trace/src/image.cpp): this board has no
// console, so only the form of `print` that takes a callable says anything here.
extern "C" void vtr_console_write(const char*, std::size_t) noexcept {}

// Weak: an image that calls throw_trace::print_uncaught has one that prints first.
namespace std {
[[gnu::weak]] void terminate() noexcept { vtr_panic_handler("std::terminate", "", 0); }
} // namespace std
