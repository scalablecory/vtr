// The runtime that a Pico 2 image needs from its platform: the C memory functions (and the ARM
// EABI's __aeabi_ names that GCC calls for them), the system pages behind tasks, text, panic
// and terminate, and the end of the program. Panic and end are weak: serving.cpp has others, for a
// list with a part that goes on after the end.
// All but text, panic and the end is mirrored in platforms/mps2-an505/src/runtime.cpp: change
// both.
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include <vtr/allocators/pool.hpp>
#include <vtr/core/printf.hpp>
#include <vtr/pico2/computer.hpp>
#include <vtr/pico2/panic_lamp.hpp>
#include <vtr/pico2/text_sink.hpp>
#include <vtr/platform/detail/panic_text.hpp>
#include <vtr/platform/platform.hpp>

// The system pages (decision 0113 item 6): every byte of RAM between the end of .bss and the
// bottom of the main stack, from link.ld's symbols. __pages_bytes is an absolute symbol: its
// address is the region's size.
extern "C" std::byte __pages_start[], __pages_bytes[];
extern "C" void vtr_pico2_rest() noexcept; // board.cpp: nobody decides any more over the pins

namespace {
// One core: the system pages and the default pool have no synchronization.
static_assert(VTR_ALLOC_MAX_CPUS == 1);
static_assert(std::is_same_v<vtr::alloc::system_page_sync, vtr::alloc::local>);
} // namespace

// The allocators' configuration: a translation unit built with other values refers to a symbol
// nothing defines, and the image does not link.
VTR_ALLOC_DEFINE_CONFIG;

// An exception's memory when it lies in no slot (vtr/cxxabi/runtime.hpp).
extern "C" void* vtr_exception_take(std::size_t bytes) noexcept {
  return vtr::alloc::default_pool::allocate(bytes, 16);
}
extern "C" void vtr_exception_give(void* memory, std::size_t bytes) noexcept {
  vtr::alloc::default_pool::deallocate(memory, bytes, 16);
}

namespace vtr::platform {
namespace detail {
void setup_pages() noexcept { alloc::install_system_pages({__pages_start, frame_pool_bytes()}); }

// A panic's text. It does without print, which a program that prints nothing does not link.
void say(const char* text) noexcept { write(text, __builtin_strlen(text)); }
void say_hex(std::uint32_t value) noexcept {
  char digits[8];
  for (int n = 7; n >= 0; --n, value >>= 4)
    digits[n] = "0123456789abcdef"[value & 15];
  write(digits, sizeof digits);
}
} // namespace detail

std::size_t frame_pool_bytes() noexcept { return reinterpret_cast<std::uintptr_t>(__pages_bytes); }

void write(const char* text, std::size_t size) noexcept {
  if (pico2::console != nullptr)
    pico2::console(text, size);
}
void print(const char* format, ...) noexcept {
  if (pico2::console == nullptr)
    return;
  va_list arguments;
  va_start(arguments, format);
  auto one = [](char c) noexcept { write(&c, 1); };
  vprintf_to(one, format, arguments);
  va_end(arguments);
}

[[noreturn, gnu::weak]] void finish(int status) noexcept {
  if (status != 0)
    vtr_panic_handler("the program ended with a failure", "", 0);
  vtr_pico2_rest();
  for (;;)
    pico2::mapped_chip::sleep();
}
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

// The program does not end, so a static object's destructor is never run: a static computer
// asks for its own.
int atexit(void (*)()) { return 0; }

[[noreturn]] void __cxa_pure_virtual() { vtr_panic_handler("pure virtual call", "", 0); }
// The EHABI personality routines (IHI 0038, 6.3): every index entry names one. Weak: an image
// that throws links the unwinder's; in any other nothing calls them.
[[noreturn, gnu::weak]] int __aeabi_unwind_cpp_pr0(int, void*, void*) noexcept {
  vtr_panic_handler("EHABI personality routine called", "", 0);
}
[[noreturn, gnu::weak]] int __aeabi_unwind_cpp_pr1(int, void*, void*) noexcept {
  vtr_panic_handler("EHABI personality routine called", "", 0);
}
[[noreturn, gnu::weak]] int __aeabi_unwind_cpp_pr2(int, void*, void*) noexcept {
  vtr_panic_handler("EHABI personality routine called", "", 0);
}
[[noreturn]] void abort() { vtr_panic_handler("abort", "", 0); }

// The pins first, for a text takes milliseconds. The text goes to who takes text, if anybody does;
// the lamp shows it to everybody.
[[noreturn, gnu::weak]] void vtr_panic_handler(const char* message, const char* file,
                                               unsigned line) noexcept {
  vtr::pico2::mapped_chip::mask_interrupts();
  vtr_pico2_rest();
  vtr::platform::detail::say_panic(message, file, line);
  vtr::pico2::show_panic(vtr::pico2::mapped_chip{});
}
}

// throw_trace::print_uncaught calls it before the text of an exception that ends the program.
extern "C" void vtr_program_ends() noexcept { vtr_pico2_rest(); }

// The text of throw_trace::print (libraries/core/throw-trace/src/image.cpp).
extern "C" void vtr_console_write(const char* text, std::size_t size) noexcept {
  vtr::platform::write(text, size);
}

// Prints the type and text of an exception that nobody caught (vtr/cxxabi/uncaught.hpp), in an
// image that throws; null in one that does not.
extern "C" [[gnu::weak]] void vtr_print_exception(void (*out)(char) noexcept) noexcept;

// What an exception that nobody catches ends in. Weak: an image that calls
// throw_trace::print_uncaught has one that prints the exception with its trace.
namespace std {
[[gnu::weak]] void terminate() noexcept {
  vtr_pico2_rest();
  if (vtr_print_exception != nullptr && vtr::pico2::console != nullptr)
    vtr_print_exception([](char c) noexcept { vtr::platform::write(&c, 1); });
  vtr_panic_handler("std::terminate", "", 0);
}
} // namespace std

// No heap: a class with a virtual destructor still names these from its deleting destructor,
// which nothing here calls.
void operator delete(void*) noexcept { vtr_panic_handler("operator delete", "", 0); }
void operator delete(void*, std::size_t) noexcept { vtr_panic_handler("operator delete", "", 0); }
