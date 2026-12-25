// Fuzzes the reading of a stranger's text into structs: with containers of their own and
// with views into a store, whole, at a JSON Pointer and one element at a time
// (bind_fuzz_check.hpp has the checks). The input is a pointer, a zero byte and a text;
// without the zero byte it is a text alone.
#include "bind_fuzz_check.hpp"
#include <cstdint>
#include <cstdio>
#include <string_view>
#include <vector>

namespace {
void check(const char* wrong) {
  if (wrong != nullptr) {
    (void)std::fprintf(stderr, "json_bind_fuzz: %s\n", wrong);
    __builtin_trap();
  }
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::string_view input(reinterpret_cast<const char*>(data), size);
  const std::size_t zero = input.find('\0');
  const bool has_pointer = zero != std::string_view::npos;
  // Each on the heap at exactly its size, so that ASan sees a read past its end.
  const std::string_view pointer_part = has_pointer ? input.substr(0, zero) : std::string_view();
  const std::string_view text_part = has_pointer ? input.substr(zero + 1) : input;
  const std::vector<char> pointer(pointer_part.begin(), pointer_part.end());
  const std::vector<char> text(text_part.begin(), text_part.end());
  const std::string_view text_view(text.data(), text.size());
  check(vtr::json::fuzz::check_struct(text_view));
  check(vtr::json::fuzz::check_list(text_view, std::string_view(pointer.data(), pointer.size())));
  return 0;
}
