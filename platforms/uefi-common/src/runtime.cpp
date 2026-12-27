// Freestanding C/C++ runtime support the compiler and the libraries require, shared by
// the UEFI platforms (x86_64-uefi, aarch64-uefi) and the arm64 kernel-image platform
// (aarch64-kernel, which the Pi boards build on): the running core's index for the
// default allocator's per-CPU state, its counters, the C memory functions, and the panic
// handler. Each platform compiles it against its own <vtr/platform/platform.hpp>.
#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include <vtr/allocators/pool.hpp>
#include <vtr/platform/platform.hpp>

// Coroutine frames come from the default pool (decision 0040): a state per core, over the
// system pages, which take chunks from memory() as they grow (decision 0113).
static_assert(vtr::platform::max_cores <= VTR_ALLOC_MAX_CPUS,
              "the toolchain's VTR_ALLOC_MAX_CPUS must cover every core the platform starts");

#if VTR_ALLOC_MAX_CPUS > 1
extern "C" unsigned vtr_cpu_index() noexcept { return vtr::platform::this_core(); }
#else
// A single-core build (review CA-4): the system pages and the default pool have no
// synchronization, so no atomic instruction, and a CPU's state no inbox.
static_assert(std::is_same_v<vtr::alloc::system_page_sync, vtr::alloc::local>);
static_assert(
    std::is_same_v<decltype(vtr::alloc::detail::cpu_state::inbox), vtr::alloc::detail::no_inbox>);
#endif

// The allocators' configuration (review CA-3): a translation unit built with other values
// refers to a symbol nothing defines, and the image does not link.
VTR_ALLOC_DEFINE_CONFIG;

// The system page source (decision 0113 item 5, declared in <vtr/allocators/pages.hpp>):
// chunks of platform::memory(), whose chunk is VTR_ALLOC_PAGE_CHUNK_BYTES. A chunk given
// back stays mapped (identity), as the heap needs.
static_assert(VTR_ALLOC_PAGE_CHUNK_BYTES > 0, "the UEFI and kernel platforms' pages grow");
void* vtr::alloc::take_system_chunks(std::size_t bytes, std::size_t align) noexcept {
  auto got = vtr::platform::memory().allocate(bytes, align);
  return got ? got->data() : nullptr;
}
void vtr::alloc::give_system_chunks(void* p, std::size_t bytes) noexcept {
  vtr::platform::memory().deallocate({static_cast<std::byte*>(p), bytes}, page_bytes);
}

// An exception's memory when it lies in no slot (vtr/cxxabi/runtime.hpp).
// Mirrored in platforms/mps2-an505/src/runtime.cpp: change both.
// Mirrored in platforms/riscv32-virt/src/runtime.cpp: change both.
extern "C" void* vtr_exception_take(std::size_t bytes) noexcept {
  return vtr::alloc::default_pool::allocate(bytes, 16);
}
extern "C" void vtr_exception_give(void* memory, std::size_t bytes) noexcept {
  vtr::alloc::default_pool::deallocate(memory, bytes, 16);
}

namespace vtr::platform {
frame_counters default_frames() noexcept {
  const auto s = alloc::default_pool::stats();
  const std::size_t allocated = s.allocations + s.large, freed = s.frees + s.large_frees;
  return {allocated, s.large, allocated > freed ? allocated - freed : 0, s.largest};
}
} // namespace vtr::platform

// The linker script's (tools/image-builder/uefi.ld, the kernel's kernel.ld): the image's
// first byte and its build-id note. The unwinder's walk (libraries/core/unwind), for the
// panic's trace.
// NOLINTBEGIN(readability-identifier-naming,bugprone-reserved-identifier): the ABI's names
extern "C" {
extern const char __image_start[];
extern const char __build_id_start[];
extern const char __build_id_end[];
struct _Unwind_Context;
int _Unwind_Backtrace(int (*step)(_Unwind_Context*, void*), void* argument);
std::uintptr_t _Unwind_GetIP(_Unwind_Context* frame);
}
// NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier)
// A frame's name, from the image's table (frame_names.cpp); null in an image without it.
extern "C" [[gnu::weak]] std::size_t vtr_frame_name(std::uintptr_t pc, bool exact, char* out,
                                                    std::size_t size) noexcept;

extern "C" {

// Measured on x86-64 by runtime_bench (platforms/x86_64-uefi README "Benchmarks"): rep
// movsb costs about 13 ns to start, so copies under 512 bytes go a word at a time;
// backward rep movsb (std) is microcoded and ten times slower than a backward word loop
// at every size; a bytewise memcmp is two to six times slower than comparing words. On
// AArch64 every size goes a word at a time (unmeasured; SCTLR.A is off, so unaligned
// words are allowed on normal memory).
// A profile built with -mstrict-align (aarch64-kernel: it runs with the MMU off, where
// memory is Device memory and an unaligned access faults) takes the word loops only when
// both pointers are word-aligned (checked once per word: aligned pointers stay aligned).
// Clang does not lower u64a's alignment below 8, so the loops' loads and stores are
// whole-word instructions.
namespace {
using u64a = std::uint64_t __attribute__((may_alias, aligned(1)));
#if defined(__x86_64__)
constexpr std::size_t rep_movsb_min = 512;
#endif
inline std::size_t word_bytes(const void* a, const void* b, std::size_t n) noexcept {
#if defined(__aarch64__) && !defined(__ARM_FEATURE_UNALIGNED)
  if ((reinterpret_cast<std::uintptr_t>(a) | reinterpret_cast<std::uintptr_t>(b)) & 7)
    return 0;
#else
  (void)a;
  (void)b;
#endif
  return n;
}

__attribute__((no_builtin)) void copy_forward_words(unsigned char* d, const unsigned char* s,
                                                    std::size_t n) {
  for (; n >= 8 && word_bytes(d, s, n); d += 8, s += 8, n -= 8)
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
  for (; n >= 8 && word_bytes(dp, sp, n); n -= 8) {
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
  for (; n >= 8 && word_bytes(p, p, n); p += 8, n -= 8)
    *reinterpret_cast<u64a*>(p) = w;
  for (; n; --n)
    *p++ = static_cast<unsigned char>(v);
#endif
  return r;
}
__attribute__((no_builtin)) int memcmp(const void* a, const void* b, std::size_t n) {
  auto* x = static_cast<const unsigned char*>(a);
  auto* y = static_cast<const unsigned char*>(b);
  for (; n >= 8 && word_bytes(x, y, n); x += 8, y += 8, n -= 8) {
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
// Mirrored in platforms/mps2-an505/src/runtime.cpp: change both.
// Mirrored in platforms/riscv32-virt/src/runtime.cpp: change both.
// Mirrored in platforms/rp2350-gpsdo-hat/src/runtime.cpp: change both.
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
// libstdc++'s throw helpers under -fno-exceptions: a std::variant's emplace returns through
// std::get, whose valueless check (unreachable without exceptions) calls abort. The TLS
// record layer's emplace links it (web_app_uefi_tls); an image that never calls it drops it.
[[noreturn]] void abort() { vtr_panic_handler("abort", "", 0); }

// The image's identity (decision 0107 item 10): "build <the GNU build id in hex> at 0x<the
// image's start>", into `out` (cut to `size`, not terminated); the length written. The
// panic prints it, and web_host::image_symbols the error page's "image:" line, so
// tools/symbolize/symbolize.py checks the log against an ELF and places its addresses.
// Written digit by digit, not through vtr::platform::format: that would link a second
// printf instance (over a buffer) into every image, about 2.8 KB.
std::size_t vtr_image_line(char* out, std::size_t size) noexcept {
  constexpr char digits[] = "0123456789abcdef";
  std::size_t at = 0;
  const auto put = [&](char c) {
    if (at < size)
      out[at++] = c;
  };
  for (const char c : {'b', 'u', 'i', 'l', 'd', ' '})
    put(c);
  // The GNU note (both ends 4-aligned): namesz, descsz, type, the name padded to 4, the id.
  const auto* note = reinterpret_cast<const std::uint32_t*>(__build_id_start);
  const std::size_t note_bytes = static_cast<std::size_t>(__build_id_end - __build_id_start);
  std::size_t id_bytes = 0;
  if (note_bytes >= 4 * sizeof(std::uint32_t)) {
    const std::size_t from = 12 + ((note[0] + 3) & ~std::uint32_t{3});
    const std::size_t bytes = note[1] < 32 ? note[1] : 32;
    const auto* raw = reinterpret_cast<const unsigned char*>(__build_id_start);
    for (; id_bytes < bytes && from + id_bytes < note_bytes; ++id_bytes) {
      put(digits[raw[from + id_bytes] >> 4]);
      put(digits[raw[from + id_bytes] & 15]);
    }
  }
  if (id_bytes == 0)
    put('-');
  for (const char c : {' ', 'a', 't', ' ', '0', 'x'})
    put(c);
  const auto start = reinterpret_cast<std::uintptr_t>(__image_start);
  for (int shift = 60; shift >= 0; shift -= 4)
    put(digits[(start >> shift) & 15]);
  return at;
}

namespace {
// The panic's trace: each frame's return address, that in the panic handler first.
constexpr int urc_no_reason = 0;
constexpr int urc_end_of_stack = 5;
constexpr unsigned panic_frames = 24;
struct panic_walk {
  unsigned frame = 0;
};
int panic_step(_Unwind_Context* frame, void* argument) {
  auto& walk = *static_cast<panic_walk*>(argument);
  const std::uintptr_t pc = _Unwind_GetIP(frame);
  if (pc == 0 || walk.frame == panic_frames)
    return urc_end_of_stack;
  // The frame's name, from the image's table (frame_names.cpp). Mirrored in trace.cpp:
  // change both.
  char name[160];
  name[0] = '\0';
  const bool named = vtr_frame_name != nullptr && vtr_frame_name(pc, false, name, sizeof name) != 0;
  vtr::platform::print("  #%u 0x%lx%s%s\n", walk.frame++, static_cast<unsigned long>(pc),
                       named ? " " : "", name);
  return urc_no_reason;
}
// Set once a panic has begun: a fault while walking the stack panics again, which then
// stops without a trace.
bool panicking = false;
} // namespace

// Weak: trace.cpp has one whose trace goes on through an interrupt, for the images that link
// it. Mirrored there: change both.
[[noreturn, gnu::weak]] void vtr_panic_handler(const char* message, const char* file,
                                               unsigned line) noexcept {
  vtr::platform::disable_interrupts();
  vtr::platform::console_try_again();
  vtr::platform::print("\nvtr panic: %s (%s:%u)\n", message, file, line);
  if (!panicking) {
    panicking = true;
    char image[96];
    const std::size_t length = vtr_image_line(image, sizeof image - 1);
    image[length] = '\0';
    vtr::platform::print("image: %s\ntrace (the panic first):\n", image);
    panic_walk walk;
    (void)_Unwind_Backtrace(panic_step, &walk);
#if VTR_ASYNC_FRAMES
    if (vtr_panic_async_trace != nullptr) // the coroutines, as trace.cpp's
      vtr_panic_async_trace();
#endif
  }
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
// Mirrored in platforms/mps2-an505/src/runtime.cpp: change both.
// Mirrored in platforms/riscv32-virt/src/runtime.cpp: change both.
namespace std {
[[gnu::weak]] void terminate() noexcept {
  if (vtr_print_exception != nullptr)
    vtr_print_exception([](char c) noexcept { vtr::platform::print("%c", c); });
  vtr_panic_handler("std::terminate", "", 0);
}
} // namespace std

// Library code does not use the general-purpose heap, but deleting destructors of
// polymorphic types reference these.
void operator delete(void*) noexcept { vtr_panic_handler("operator delete", "", 0); }
void operator delete(void*, std::size_t) noexcept { vtr_panic_handler("operator delete", "", 0); }
