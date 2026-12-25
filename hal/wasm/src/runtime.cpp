// The functions that the compiler calls by name in a WebAssembly module, and the way out of a
// panic, whose other end is page/module.js.
#include <cstddef>
#include <cstdint>
#include <exception>
#include <vtr/core/panic.hpp>
#include <vtr/wasm/detail/multiply.hpp>

extern "C" {
// The linker makes it: the constructors of the module's globals.
void __wasm_call_ctors();

[[clang::import_module("vtr"), clang::import_name("panic")]] void
vtr_wasm_panic(const char* message, std::size_t length, const char* file, std::size_t file_length,
               unsigned line) noexcept;

// The module's entry point (cmake/vtr-wasm.cmake), which the page calls once, before anything
// else. Without this call of the constructors the linker would run them at every export.
void _initialize() { __wasm_call_ctors(); }

// memory.copy and memory.fill, one instruction each, which the compiler emits for the builtins;
// it does not call back.
void* memcpy(void* dst, const void* src, std::size_t n) noexcept {
  return __builtin_memcpy(dst, src, n);
}
void* memmove(void* dst, const void* src, std::size_t n) noexcept {
  return __builtin_memmove(dst, src, n);
}
void* memset(void* dst, int c, std::size_t n) noexcept { return __builtin_memset(dst, c, n); }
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

__extension__ __int128 __multi3(__int128 a, __int128 b) {
  __extension__ using wide = unsigned __int128;
  const auto words = [](__int128 v) {
    return vtr::wasm::detail::two_words{static_cast<std::uint64_t>(v),
                                        static_cast<std::uint64_t>(static_cast<wide>(v) >> 64)};
  };
  const auto out = vtr::wasm::detail::multiply(words(a), words(b));
  return static_cast<__int128>((static_cast<wide>(out.high) << 64) | out.low);
}

[[noreturn]] void vtr_panic_handler(const char* message, const char* file, unsigned line) noexcept {
  vtr_wasm_panic(message, strlen(message), file, strlen(file), line);
  __builtin_trap(); // a page that gave a `panic` which returns
}
[[noreturn]] void abort() { vtr_panic_handler("abort", "", 0); }
[[noreturn]] void __cxa_pure_virtual() { vtr_panic_handler("pure virtual call", "", 0); }
}

// libstdc++ calls this when a hardened precondition fails.
namespace std {
void terminate() noexcept { vtr_panic_handler("std::terminate", "", 0); }
} // namespace std
