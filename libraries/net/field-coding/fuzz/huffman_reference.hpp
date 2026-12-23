// A Huffman decoder without tables to compare huffman_decode with: it takes one bit at a
// time and looks for the code so far among the symbols of RFC 7541 Appendix B. For the fuzz
// target and the tests only.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vtr/field_coding/huffman.hpp>

namespace vtr::field_coding::testing {

// The whole decoded text; nothing for what huffman_decode refuses.
inline std::optional<std::string> reference_decode(std::span<const std::byte> in) {
  std::string out;
  std::uint32_t code = 0; // the bits since the last symbol
  int length = 0;
  for (std::size_t bit = 0; bit < in.size() * 8; ++bit) {
    code = code << 1 | (static_cast<std::uint32_t>(in[bit / 8]) >> (7 - bit % 8) & 1);
    if (++length < 5)
      continue; // no code is shorter
    for (int s = 0; s <= 256; ++s) {
      if (huffman_table[s].bits != length || huffman_table[s].code != code)
        continue;
      if (s == 256)
        return std::nullopt; // EOS inside a string
      out += static_cast<char>(s);
      code = 0;
      length = 0;
      break;
    }
  }
  if (length > 7 || code != (1u << length) - 1) // padding: under 8 bits, all ones (5.2)
    return std::nullopt;
  return out;
}

} // namespace vtr::field_coding::testing
