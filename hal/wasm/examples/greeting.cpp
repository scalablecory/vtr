// A module that greets whom the page names. The page is greeting.html.
#include <cstddef>
#include <string_view>
#include <vtr/wasm/module.hpp>

constinit vtr::wasm::text_buffer<256> shared;
VTR_WASM_TEXT(shared)

VTR_WASM_EXPORT(greet) unsigned greet(unsigned length) {
  constexpr std::string_view hello = "Hello, ";
  const std::string_view name = shared.received(length);
  char out[64];
  if (name.empty() || hello.size() + name.size() + 1 > sizeof out)
    return shared.answer("Hello, whoever you are.");
  std::size_t at = hello.copy(out, hello.size());
  at += name.copy(out + at, name.size());
  out[at++] = '.';
  return shared.answer({out, at});
}
