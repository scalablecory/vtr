// Freestanding C/C++ runtime support the compiler and the libraries require, shared by
// the UEFI platforms (x86_64-uefi, aarch64-uefi): the default coroutine frame allocator,
// the C memory functions, and the panic handler. Each platform compiles it against its
// own <vtr/platform/platform.hpp>.
#include <cstddef>
#include <cstdint>
#include <new>
#include <vtr/allocators/heap.hpp>
#include <vtr/coro/frame.hpp>
#include <vtr/platform/platform.hpp>

namespace vtr::platform::detail {
alloc::free_list_heap* heap = nullptr;

namespace {
// Coroutine frames: size classes first (O(1)), the first-fit heap (O(n) free) only for
// what fits none. Built on first use, not by a static constructor: the entry runs
// `.init_array`, but the footprint gates keep it empty, and nothing may rely on one.
void* heap_frame_allocate(frame_resource*, std::size_t n) noexcept {
  return heap ? heap->allocate(n, 16) : nullptr;
}
void heap_frame_deallocate(frame_resource*, void* p, std::size_t) noexcept { heap->deallocate(p); }
frame_resource heap_frames{&heap_frame_allocate, &heap_frame_deallocate};
using default_frame_pools = frame_pool_set<fixed_frame_pool<256, 128>, fixed_frame_pool<1024, 64>,
                                           fixed_frame_pool<4096, 32>, fixed_frame_pool<16384, 8>>;
alignas(default_frame_pools) std::byte frames_storage[sizeof(default_frame_pools)];
default_frame_pools* frames = nullptr;

default_frame_pools& frame_pools() noexcept {
  if (!frames)
    frames = new (frames_storage) default_frame_pools(&heap_frames);
  return *frames;
}
} // namespace
} // namespace vtr::platform::detail

namespace vtr::platform {
frame_counters default_frames() noexcept {
  auto& f = detail::frame_pools();
  return {f.allocations(), f.fallbacks(), f.in_use(), f.largest()};
}
} // namespace vtr::platform

extern "C" {

// Measured on x86-64 by runtime_bench (platforms/x86_64-uefi README "Benchmarks"): rep
// movsb costs about 13 ns to start, so copies under 512 bytes go a word at a time;
// backward rep movsb (std) is microcoded and ten times slower than a backward word loop
// at every size; a bytewise memcmp is two to six times slower than comparing words. On
// AArch64 every size goes a word at a time (unmeasured; SCTLR.A is off, so unaligned
// words are allowed on normal memory).
namespace {
using u64a = std::uint64_t __attribute__((may_alias, aligned(1)));
#if defined(__x86_64__)
constexpr std::size_t rep_movsb_min = 512;
#endif

__attribute__((no_builtin)) void copy_forward_words(unsigned char* d, const unsigned char* s,
                                                    std::size_t n) {
  for (; n >= 8; d += 8, s += 8, n -= 8)
    *reinterpret_cast<u64a*>(d) = *reinterpret_cast<const u64a*>(s);
  for (; n; --n)
    *d++ = *s++;
}
} // namespace

__attribute__((no_builtin)) void* memcpy(void* d, const void* s, std::size_t n) {
  void* r = d;
#if defined(__x86_64__)
  if (n >= rep_movsb_min) {
    asm volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(n) : : "memory");
    return r;
  }
#endif
  copy_forward_words(static_cast<unsigned char*>(d), static_cast<const unsigned char*>(s), n);
  return r;
}
__attribute__((no_builtin)) void* memmove(void* d, const void* s, std::size_t n) {
  auto* dp = static_cast<unsigned char*>(d);
  auto* sp = static_cast<const unsigned char*>(s);
  if (dp <= sp || dp >= sp + n)
    return memcpy(d, s, n); // forward is safe: dst before src, or no overlap
  // dst inside src: copy from the end. Each word is loaded before it is stored, and the
  // later loads are below the stores (dst > src).
  dp += n;
  sp += n;
  for (; n >= 8; n -= 8) {
    dp -= 8;
    sp -= 8;
    *reinterpret_cast<u64a*>(dp) = *reinterpret_cast<const u64a*>(sp);
  }
  while (n--)
    *--dp = *--sp;
  return d;
}
__attribute__((no_builtin)) void* memset(void* d, int v, std::size_t n) {
  void* r = d;
#if defined(__x86_64__)
  asm volatile("rep stosb" : "+D"(d), "+c"(n) : "a"(v) : "memory");
#else
  auto* p = static_cast<unsigned char*>(d);
  const std::uint64_t w = 0x0101010101010101ull * static_cast<unsigned char>(v);
  for (; n >= 8; p += 8, n -= 8)
    *reinterpret_cast<u64a*>(p) = w;
  for (; n; --n)
    *p++ = static_cast<unsigned char>(v);
#endif
  return r;
}
__attribute__((no_builtin)) int memcmp(const void* a, const void* b, std::size_t n) {
  auto* x = static_cast<const unsigned char*>(a);
  auto* y = static_cast<const unsigned char*>(b);
  for (; n >= 8; x += 8, y += 8, n -= 8) {
    std::uint64_t u = *reinterpret_cast<const u64a*>(x), v = *reinterpret_cast<const u64a*>(y);
    if (u != v) {
      u = __builtin_bswap64(u); // the first differing byte decides: compare big-endian
      v = __builtin_bswap64(v);
      return u < v ? -1 : 1;
    }
  }
  for (; n; ++x, ++y, --n)
    if (*x != *y)
      return *x < *y ? -1 : 1;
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
  vtr::platform::disable_interrupts();
  vtr::platform::print("\nvtr panic: %s (%s:%u)\n", message, file, line);
  vtr::platform::finish(1);
}

void* vtr_frame_allocate(std::size_t size) noexcept {
  auto& f = vtr::platform::detail::frame_pools();
  void* p = f.allocate(&f, size);
  if (!p)
    vtr_panic_handler("coroutine frame allocation failed", __FILE__, __LINE__);
  return p;
}
void vtr_frame_deallocate(void* p, std::size_t size) noexcept {
  auto& f = vtr::platform::detail::frame_pools();
  f.deallocate(&f, p, size);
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
