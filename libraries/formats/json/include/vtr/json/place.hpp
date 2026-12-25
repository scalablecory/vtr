// Where in a text an offset is, as an editor counts: the line and the column.
#pragma once

#include <cstddef>
#include <string_view>

namespace vtr::json {

// A line and a column of a text, both from 1. A line ends with a "\n", a column is one
// character, whatever its bytes.
struct place {
  std::size_t line = 1;
  std::size_t column = 1;
  friend bool operator==(const place&, const place&) = default;
};

// The place of byte `offset` of `text` (a `read_failure`'s offset); of the text's end when
// `offset` is past it.
constexpr place place_of(std::string_view text, std::size_t offset) noexcept {
  place at;
  for (const char c : text.substr(0, offset)) {
    if (c == '\n') {
      ++at.line;
      at.column = 1;
    } else if ((static_cast<unsigned char>(c) & 0xc0) != 0x80) { // not inside a character
      ++at.column;
    }
  }
  return at;
}

} // namespace vtr::json
