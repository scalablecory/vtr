// Fuzzes the Huffman decoder, the string-literal reader and both integer widths. The decoder
// accepts, refuses and decodes as one without tables does; a string that decodes re-encodes
// to the same octets (the code is canonical and its padding unique), and an integer that
// decodes re-encodes to a value that decodes the same.
#include "huffman_reference.hpp"
#include <cstdint>
#include <cstring>
#include <vector>
#include <vtr/field_coding/huffman.hpp>
#include <vtr/field_coding/integer.hpp>

namespace fc = vtr::field_coding;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 1 || size > (1 << 16))
    return 0;
  const std::span<const std::byte> in(reinterpret_cast<const std::byte*>(data), size);
  const int prefix = 1 + (data[0] & 7); // 1 to 8 bits
  const auto rest = in.subspan(1);

  // The rest as a Huffman string, decoded into an exact-size buffer and then a short one.
  std::vector<char> out(rest.size() * 8 / 5 + 1);
  const auto n = fc::huffman_decode(rest, out);
  if (rest.size() <= 256) { // the reference is slow
    const auto expected = fc::testing::reference_decode(rest);
    if (expected.has_value() != n.has_value() ||
        (n && *expected != std::string_view(out.data(), *n)))
      __builtin_trap();
  }
  if (n) {
    if (*n > out.size())
      __builtin_trap();
    const std::string_view s(out.data(), *n);
    if (fc::huffman_size(s) != rest.size())
      __builtin_trap();
    std::vector<std::byte> again(rest.size());
    if (fc::huffman_encode(s, again.data()) != rest.size() ||
        (!rest.empty() && std::memcmp(again.data(), rest.data(), rest.size()) != 0))
      __builtin_trap();
    char few[3];
    const auto m = fc::huffman_decode(rest, few);
    if (!m || *m != *n || std::memcmp(few, out.data(), *n < 3 ? *n : 3) != 0)
      __builtin_trap();
  }

  // Integers at both widths, with the prefix the first octet picks.
  const auto v32 = fc::decode_integer(rest, prefix);
  if (v32) {
    std::byte b[16];
    const std::size_t k = fc::encode_integer(b, v32->value, prefix, 0);
    const auto back = fc::decode_integer({b, k}, prefix);
    if (!back || back->value != v32->value || k > v32->used || k != back->used)
      __builtin_trap();
  }
  const auto v64 = fc::decode_integer<std::uint64_t>(rest, prefix);
  if (v64) {
    std::byte b[16];
    const std::size_t k = fc::encode_integer(b, v64->value, prefix, 0);
    const auto back = fc::decode_integer<std::uint64_t>({b, k}, prefix);
    if (!back || back->value != v64->value || k > v64->used)
      __builtin_trap();
  }
  if (v32 && (!v64 || v64->value != v32->value))
    __builtin_trap(); // the wider width reads all the narrower one does

  // A string literal at each prefix QPACK and HPACK use.
  std::size_t at = 0;
  const auto lit = prefix == 3   ? fc::read_string<3>(rest, at)
                   : prefix == 5 ? fc::read_string<5>(rest, at)
                                 : fc::read_string<7>(rest, at);
  if (lit) {
    // The octets end where the position moved to, inside the input.
    if (at > rest.size() || lit->raw.data() + lit->raw.size() != rest.data() + at)
      __builtin_trap();
    std::vector<char> text(lit->raw.size() * 8 / 5 + 1);
    (void)fc::decode_string(*lit, text);
  }
  return 0;
}
