// Freestanding C/C++ runtime support the compiler and the libraries require.
#include <cstddef>
#include <cstdint>
#include <vtr/allocators/heap.hpp>
#include <vtr/platform/cpu.hpp>
#include <vtr/platform/platform.hpp>

namespace vtr::platform::detail {
alloc::free_list_heap* heap = nullptr;
}

extern "C" {

__attribute__((no_builtin)) void* memcpy(void* d, const void* s, std::size_t n) {
  void* r = d;
  asm volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(n) : : "memory");
  return r;
}
__attribute__((no_builtin)) void* memmove(void* d, const void* s, std::size_t n) {
  auto* dp = static_cast<unsigned char*>(d);
  auto* sp = static_cast<const unsigned char*>(s);
  if (dp <= sp || dp >= sp + n)
    return memcpy(d, s, n);
  dp += n - 1;
  sp += n - 1;
  asm volatile("std; rep movsb; cld" : "+D"(dp), "+S"(sp), "+c"(n) : : "memory");
  return d;
}
__attribute__((no_builtin)) void* memset(void* d, int v, std::size_t n) {
  void* r = d;
  asm volatile("rep stosb" : "+D"(d), "+c"(n) : "a"(v) : "memory");
  return r;
}
__attribute__((no_builtin)) int memcmp(const void* a, const void* b, std::size_t n) {
  auto* x = static_cast<const unsigned char*>(a);
  auto* y = static_cast<const unsigned char*>(b);
  for (std::size_t i = 0; i < n; ++i)
    if (x[i] != y[i])
      return x[i] < y[i] ? -1 : 1;
  return 0;
}
__attribute__((no_builtin)) int bcmp(const void* a, const void* b, std::size_t n) {
  return memcmp(a, b, n);
}
// Named through an asm label: <cstring> declares C++ overloads of memchr.
void* vtr_memchr(const void* s, int c, std::size_t n) __asm__("memchr");
__attribute__((no_builtin)) void* vtr_memchr(const void* s, int c, std::size_t n) {
  auto* p = static_cast<const unsigned char*>(s);
  for (std::size_t i = 0; i < n; ++i)
    if (p[i] == static_cast<unsigned char>(c))
      return const_cast<unsigned char*>(p + i);
  return nullptr;
}
__attribute__((no_builtin)) std::size_t strlen(const char* s) {
  std::size_t n = 0;
  while (s[n])
    ++n;
  return n;
}

// Static destructors never run (the image powers off instead of returning).
void* __dso_handle = nullptr;
int __cxa_atexit(void (*)(void*), void*, void*) { return 0; }
[[noreturn]] void __cxa_pure_virtual() { vtr_panic_handler("pure virtual call", "", 0); }

[[noreturn]] void vtr_panic_handler(const char* message, const char* file, unsigned line) noexcept {
  vtr::platform::cpu::cli();
  vtr::platform::print("\nvtr panic: %s (%s:%u)\n", message, file, line);
  vtr::platform::finish(1);
}

void* vtr_frame_allocate(std::size_t size) noexcept {
  void* p = vtr::platform::detail::heap ? vtr::platform::detail::heap->allocate(size, 16) : nullptr;
  if (!p)
    vtr_panic_handler("coroutine frame allocation failed", __FILE__, __LINE__);
  return p;
}
void vtr_frame_deallocate(void* p, std::size_t) noexcept {
  vtr::platform::detail::heap->deallocate(p);
}
}

// libstdc++ calls this when a noexcept boundary or a hardened precondition fails.
namespace std {
void terminate() noexcept { vtr_panic_handler("std::terminate", "", 0); }
} // namespace std

// Library code does not use the general-purpose heap, but deleting destructors of
// polymorphic types reference these.
void operator delete(void*) noexcept { vtr_panic_handler("operator delete", "", 0); }
void operator delete(void*, std::size_t) noexcept { vtr_panic_handler("operator delete", "", 0); }
