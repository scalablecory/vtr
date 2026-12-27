// The numbers of the name table's function rows (names.hpp) and of the line table's parts
// (lines.hpp): seven bits a byte, the lowest first, each byte but the last with its high bit
// set, as tools/image-builder/trace_names.py's `number` and `difference` write them (change
// both). Both readers share this one (src/numbers.cpp), so an image that names its frames and
// prints their lines carries a single copy.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace vtr::throw_trace::detail {

// Reads numbers on through `bytes`, and says when it was asked for more than there is.
struct number_reader {
  std::span<const std::byte> bytes; // what is left to read
  bool past = false;                // a read ran out of bytes; set by number()
  // The next number, at most five bytes; 0 and `past` set when the bytes end first.
  std::uint32_t number() noexcept;
  // The next number read as a signed difference: 0, 1, 2, 3 stand for 0, -1, 1, -2.
  std::int32_t difference() noexcept;
};

} // namespace vtr::throw_trace::detail
