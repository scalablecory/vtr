// What a WebAssembly module and the page that loads it say to each other.
//
//   #include <vtr/wasm/module.hpp>
//   constinit vtr::wasm::text_buffer<256> shared;
//   VTR_WASM_TEXT(shared)
//   VTR_WASM_EXPORT(echo) unsigned echo(unsigned length) {
//     return shared.answer(shared.received(length));
//   }
//
// Numbers cross as arguments and results. Text crosses as UTF-8 in one buffer of the module:
// the page writes it and gives a length, and the module answers with a length. The page's side
// is hal/wasm/page/module.js.
//
// A module has one thread and no clock, storage or random numbers: the page gives it what it
// needs. A panic calls the import `vtr.panic` with the message, and stops the module.
#pragma once

#include <cstddef>
#include <string_view>
#include <vtr/core/panic.hpp>

// A function that the page calls by NAME. On another target it is an ordinary function with C
// linkage, so that a native test can call it.
#ifdef __wasm__
#define VTR_WASM_EXPORT(name) extern "C" [[clang::export_name(#name)]]
#else
#define VTR_WASM_EXPORT(name) extern "C"
#endif

// The declaration of a function of the page's that the module calls by NAME: one of those that
// the page gives to `Module.load`. It returns before the module goes on, so what the page has
// to wait for cannot be asked for in this way. On another target the test defines it.
#ifdef __wasm__
#define VTR_WASM_IMPORT(name) extern "C" [[clang::import_module("page"), clang::import_name(#name)]]
#else
#define VTR_WASM_IMPORT(name) extern "C"
#endif

// The exports by which page/module.js finds BUFFER, a text_buffer. Once in a module.
#define VTR_WASM_TEXT(buffer)                                                                      \
  VTR_WASM_EXPORT(text_at) char* text_at() { return (buffer).data(); }                             \
  VTR_WASM_EXPORT(text_size) unsigned text_size() { return (buffer).size(); }

namespace vtr::wasm {

// The memory in which text crosses. The page writes it only between two calls, so a view of
// what it sent stays valid until the module answers or returns.
template <std::size_t Size>
class text_buffer {
  static_assert(Size > 0 && Size <= 0x7fffffff, "a length crosses as a 32-bit number");

public:
  constexpr char* data() noexcept { return bytes_; }
  static constexpr unsigned size() noexcept { return static_cast<unsigned>(Size); }

  // The text that the page wrote, `length` bytes of it. A length past the end is a fault of the
  // page's code and panics. The bytes are the page's: check them as any input.
  [[nodiscard]] constexpr std::string_view received(unsigned length) const noexcept {
    VTR_ASSERT(length <= Size);
    return {bytes_, length};
  }
  // Writes the answer, which may be a part of the buffer itself, and gives its length. An
  // answer that does not fit panics: text cut off would look like an answer.
  [[nodiscard]] constexpr unsigned answer(std::string_view text) noexcept {
    VTR_ASSERT(text.size() <= Size);
    std::char_traits<char>::move(bytes_, text.data(), text.size());
    return static_cast<unsigned>(text.size());
  }

private:
  char bytes_[Size]{}; // written by the page and by `answer`
};

} // namespace vtr::wasm
