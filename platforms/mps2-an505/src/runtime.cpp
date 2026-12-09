// The runtime a freestanding Cortex-M image needs from its platform: the C memory
// functions (and the ARM EABI's __aeabi_ names GCC calls for them), panic and terminate,
// coroutine frames from fixed pools, and the end of run.
#include <cstddef>
#include <cstdint>
#include <new>
#include <vtr/coro/frame.hpp>
#include <vtr/platform/platform.hpp>

namespace {
// Sized for the constrained profile's compositions (the demo's frames are under 256 bytes;
// largest() is reported so a composition can size its own). No fallback: the pools are the
// whole of frame memory.
using frame_pools_type =
    vtr::frame_pool_set<vtr::fixed_frame_pool<128, 32>, vtr::fixed_frame_pool<512, 16>,
                        vtr::fixed_frame_pool<2048, 4>>;
// The set's fallback when every class it fits is empty: nothing. A null fallback would mean
// the profile default, which is vtr_frame_allocate below, so exhaustion would recurse
// instead of failing.
vtr::frame_resource no_more_frames{
    [](vtr::frame_resource*, std::size_t) noexcept -> void* { return nullptr; },
    [](vtr::frame_resource*, void*, std::size_t) noexcept {
      vtr_panic_handler("frame freed to no pool", __FILE__, __LINE__);
    }};
alignas(frame_pools_type) std::byte pools_storage[sizeof(frame_pools_type)];
frame_pools_type* pools = nullptr;
frame_pools_type& frame_pools() noexcept {
  if (!pools)
    pools = new (pools_storage) frame_pools_type(&no_more_frames);
  return *pools;
}
} // namespace

namespace vtr::platform {
frame_counters default_frames() noexcept {
  auto& f = frame_pools();
  return {f.allocations(), f.fallbacks(), f.in_use(), f.largest()};
}
std::size_t frame_pool_bytes() noexcept { return sizeof(frame_pools_type); }

[[noreturn]] void finish(int status) noexcept { cortex_m::semihosting_exit(status == 0 ? 33 : 35); }
} // namespace vtr::platform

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
std::size_t strlen(const char* s) noexcept {
  std::size_t n = 0;
  while (s[n])
    ++n;
  return n;
}

// ARM run-time ABI (IHI 0043, 4.3.4): GCC calls these for copies and clears it emits
// itself. Note __aeabi_memset's argument order: destination, size, value.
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

[[noreturn]] void __cxa_pure_virtual() { vtr_panic_handler("pure virtual call", "", 0); }

[[noreturn]] void vtr_panic_handler(const char* message, const char* file, unsigned line) noexcept {
  vtr::platform::disable_interrupts();
  vtr::platform::print("\nvtr panic: %s (%s:%u)\n", message, file, line);
  vtr::platform::finish(1);
}

void* vtr_frame_allocate(std::size_t size) noexcept {
  auto& f = frame_pools();
  void* p = f.allocate(&f, size);
  if (!p)
    vtr_panic_handler("coroutine frame allocation failed", __FILE__, __LINE__);
  return p;
}
void vtr_frame_deallocate(void* p, std::size_t size) noexcept {
  auto& f = frame_pools();
  f.deallocate(&f, p, size);
}
}

// libstdc++ calls this when a noexcept boundary or a hardened precondition fails.
namespace std {
void terminate() noexcept { vtr_panic_handler("std::terminate", "", 0); }
} // namespace std
