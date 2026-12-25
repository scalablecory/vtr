// The runtime a freestanding RV32 image needs from its platform: the C memory functions,
// panic and terminate, the system pages behind coroutine frames and the allocator family,
// and the end of run.
#include <cstddef>
#include <cstdint>
#include <new>
#include <vtr/allocators/pool.hpp>
#include <vtr/platform/platform.hpp>

// The system pages (decisions 0040 and 0113 item 6), as on the Cortex-M profile: every
// byte of RAM between the end of .bss and the main stack's guard, from link.ld's symbols;
// there is nothing behind them. __pages_bytes is an absolute symbol: its address is the
// region's size.
extern "C" std::byte __pages_start[], __pages_bytes[];

namespace {
// One CPU (the single-core profile, review CA-4): no synchronization in the system pages
// or the default pool, so no atomic instruction there, and a CPU's state has no inbox.
static_assert(VTR_ALLOC_MAX_CPUS == 1);
static_assert(std::is_same_v<vtr::alloc::system_page_sync, vtr::alloc::local>);
static_assert(
    std::is_same_v<decltype(vtr::alloc::detail::cpu_state::inbox), vtr::alloc::detail::no_inbox>);
} // namespace

// The allocators' configuration (review CA-3): a translation unit built with other values
// refers to a symbol nothing defines, and the image does not link.
VTR_ALLOC_DEFINE_CONFIG;

// An exception's memory when it lies in no slot (vtr/cxxabi/runtime.hpp).
// Mirrored in platforms/uefi-common/src/runtime.cpp: change both.
extern "C" void* vtr_exception_take(std::size_t bytes) noexcept {
  return vtr::alloc::default_pool::allocate(bytes, 16);
}
extern "C" void vtr_exception_give(void* memory, std::size_t bytes) noexcept {
  vtr::alloc::default_pool::deallocate(memory, bytes, 16);
}

namespace vtr::platform {
namespace detail {
void setup_pages() noexcept { alloc::install_system_pages({__pages_start, frame_pool_bytes()}); }
} // namespace detail

frame_counters default_frames() noexcept {
  const auto s = alloc::default_pool::stats();
  const auto allocated = static_cast<std::size_t>(s.allocations + s.large);
  const auto freed = static_cast<std::size_t>(s.frees + s.large_frees);
  return {allocated, static_cast<std::size_t>(s.large), allocated > freed ? allocated - freed : 0,
          static_cast<std::size_t>(s.largest)};
}
std::size_t frame_pool_bytes() noexcept { return reinterpret_cast<std::uintptr_t>(__pages_bytes); }

[[noreturn]] void finish(int status) noexcept { riscv::semihosting_exit(status == 0 ? 33 : 35); }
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
// An asm label avoids the C++ overloads declared by <cstring>.
// Mirrored in platforms/mps2-an505/src/runtime.cpp: change both.
// Mirrored in platforms/uefi-common/src/runtime.cpp: change both.
// Mirrored in platforms/rp2350-gpsdo-hat/src/runtime.cpp: change both.
void* vtr_memchr(const void* s, int c, std::size_t n) noexcept __asm__("memchr");
void* vtr_memchr(const void* s, int c, std::size_t n) noexcept {
  const auto* p = static_cast<const unsigned char*>(s);
  for (std::size_t i = 0; i < n; ++i)
    if (p[i] == static_cast<unsigned char>(c))
      return const_cast<unsigned char*>(p + i);
  return nullptr;
}
std::size_t strlen(const char* s) noexcept {
  std::size_t n = 0;
  while (s[n])
    ++n;
  return n;
}

[[noreturn]] void __cxa_pure_virtual() { vtr_panic_handler("pure virtual call", "", 0); }
// libstdc++'s throw helpers under -fno-exceptions call abort (a std::variant's valueless
// check, unreachable without exceptions; the TLS record layer links it): the panic, not
// newlib's (review M4R-11, as in uefi-common's runtime).
[[noreturn]] void abort() { vtr_panic_handler("abort", "", 0); }

[[noreturn]] void vtr_panic_handler(const char* message, const char* file, unsigned line) noexcept {
  vtr::platform::disable_interrupts();
  vtr::platform::console_try_again();
  vtr::platform::print("\nvtr panic: %s (%s:%u)\n", message, file, line);
  vtr::platform::finish(1);
}
}

// The text of throw_trace::print (libraries/core/throw-trace/src/image.cpp).
extern "C" void vtr_console_write(const char* text, std::size_t size) noexcept {
  vtr::platform::write(text, size);
}

// Prints the type and text of an exception that nobody caught (vtr/cxxabi/uncaught.hpp), in an
// image that throws; null in one that does not.
extern "C" [[gnu::weak]] void vtr_print_exception(void (*out)(char) noexcept) noexcept;

// What an exception that nobody catches ends in, a noexcept function that throws, and a
// hardened precondition of libstdc++. Weak: an image that calls throw_trace::print_uncaught
// has one that prints the exception with its trace.
// Mirrored in platforms/uefi-common/src/runtime.cpp: change both.
namespace std {
[[gnu::weak]] void terminate() noexcept {
  if (vtr_print_exception != nullptr)
    vtr_print_exception([](char c) noexcept { vtr::platform::print("%c", c); });
  vtr_panic_handler("std::terminate", "", 0);
}
} // namespace std

// No heap: a class with a virtual destructor still names these from its deleting
// destructor (as in uefi-common's runtime), which nothing here calls.
void operator delete(void*) noexcept { vtr_panic_handler("operator delete", "", 0); }
void operator delete(void*, std::size_t) noexcept { vtr_panic_handler("operator delete", "", 0); }
