// A UTF-8 text read as UTF-16 (RFC 3629; Unicode 3.9, D91), one unit after the other and without
// a buffer for them: what a file system with UTF-16 names compares and writes.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace vtr {

// The text must outlive it.
class utf16_reader {
public:
  constexpr explicit utf16_reader(std::string_view text) noexcept : rest_(text) {}
  // The next unit is in `out`. False at the end, and before a part that is malformed (overlong, a
  // surrogate, past U+10FFFF, truncated), which bad() tells apart.
  constexpr bool next(char16_t& out) noexcept {
    if (low_ != 0) {
      out = std::exchange(low_, u'\0');
      return true;
    }
    if (rest_.empty())
      return false;
    const auto lead = static_cast<unsigned char>(rest_[0]);
    std::size_t bytes = 4;
    std::uint32_t point = lead & 0x07;
    if (lead < 0x80) {
      point = lead;
      bytes = 1;
    } else if ((lead & 0xe0) == 0xc0) {
      point = lead & 0x1f;
      bytes = 2;
    } else if ((lead & 0xf0) == 0xe0) {
      point = lead & 0x0f;
      bytes = 3;
    } else if ((lead & 0xf8) != 0xf0) {
      bad_ = true;
      return false;
    }
    bad_ = bytes > rest_.size();
    for (std::size_t k = 1; k < bytes && !bad_; ++k) {
      const auto more = static_cast<unsigned char>(rest_[k]);
      bad_ = (more & 0xc0) != 0x80;
      point = (point << 6) | (more & 0x3f);
    }
    constexpr std::uint32_t least[5] = {0, 0, 0x80, 0x800, 0x10000};
    if (bad_ || point < least[bytes] || point > 0x10ffff || (point >= 0xd800 && point <= 0xdfff)) {
      bad_ = true;
      return false;
    }
    rest_.remove_prefix(bytes);
    out = static_cast<char16_t>(point);
    if (point >= 0x10000) {
      out = static_cast<char16_t>(0xd800 + ((point - 0x10000) >> 10));
      low_ = static_cast<char16_t>(0xdc00 + (point & 0x3ff));
    }
    return true;
  }
  [[nodiscard]] constexpr bool bad() const noexcept { return bad_; }

private:
  std::string_view rest_;
  char16_t low_ = 0; // the second unit of the character just read
  bool bad_ = false;
};

// How many units a UTF-8 text has; 0 for an empty one and for a malformed one.
constexpr std::size_t utf16_size(std::string_view text) noexcept {
  std::size_t size = 0;
  utf16_reader from(text);
  for (char16_t unit = 0; from.next(unit);)
    ++size;
  return from.bad() ? 0 : size;
}

} // namespace vtr
