// Writes a field value as HPACK and QPACK do (a string literal, Huffman-coded when that is
// shorter), reads it back, and decodes an RFC 7541 C.1 integer. Prints each step; exits 1
// if any gives the wrong answer.
#include <cstdio>
#include <string_view>
#include <vtr/field_coding/huffman.hpp>
#include <vtr/field_coding/integer.hpp>

namespace fc = vtr::field_coding;

int main() {
  constexpr std::string_view value = "www.example.com";
  std::byte out[64];
  const std::size_t n = fc::encode_string(out, value);
  std::printf("\"%.*s\": %zu octets as a literal (%zu raw)\n", static_cast<int>(value.size()),
              value.data(), n, value.size() + 1);
  std::size_t at = 0;
  const auto lit = fc::read_string({out, n}, at);
  if (!lit || !lit->huffman || at != n)
    return 1;
  char text[64];
  const auto len = fc::decode_string(*lit, text);
  if (!len || std::string_view(text, *len) != value)
    return 1;
  std::printf("read back \"%.*s\"\n", static_cast<int>(*len), text);

  const std::byte c1[] = {std::byte{0x1f}, std::byte{0x9a}, std::byte{0x0a}};
  const auto v = fc::decode_integer(c1, 5);
  if (!v || v->value != 1337 || v->used != 3)
    return 1;
  std::printf("1f9a0a with a 5-bit prefix is %u\n", static_cast<unsigned>(v->value));
  return 0;
}
