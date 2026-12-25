// A stranger's name as text that a display, a log or a terminal can show.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace vtr::mdns::detail {

// The bytes of the UTF-8 character at the start of `raw` (not empty) and its number; size 0
// for bytes that are none (RFC 3629 4: nothing overlong, no surrogate, at most U+10FFFF).
struct utf8_character {
  std::size_t size = 0;
  std::uint32_t code = 0;
};
constexpr utf8_character utf8_at(std::span<const std::uint8_t> raw) noexcept {
  const std::uint8_t lead = raw[0];
  if (lead < 0x80)
    return {1, lead};
  const std::size_t size = lead >= 0xf0 ? 4 : lead >= 0xe0 ? 3 : 2;
  if (lead < 0xc2 || lead > 0xf4 || raw.size() < size)
    return {};
  std::uint32_t code = lead & (0x7fu >> size);
  for (std::size_t i = 1; i < size; ++i) {
    if ((raw[i] & 0xc0) != 0x80)
      return {};
    code = (code << 6) | (raw[i] & 0x3fu);
  }
  const std::uint32_t least = size == 2 ? 0x80 : size == 3 ? 0x800 : 0x10000;
  if (code < least || code > 0x10ffff || (code >= 0xd800 && code < 0xe000))
    return {};
  return {size, code};
}

// Whether a character does something to a display other than to show itself: a control
// character, the end of a line or paragraph, or a change of the direction of writing.
constexpr bool steers_display(std::uint32_t code) noexcept {
  return code < 0x20 || (code >= 0x7f && code < 0xa0) || code == 0x2028 || code == 0x2029 ||
         (code >= 0x202a && code <= 0x202e) || (code >= 0x2066 && code <= 0x2069);
}

// Writes `raw` to `out` with one question mark for each character that steers_display() and
// each byte that is not UTF-8; returns the length, which is never over raw.size(). No NUL.
constexpr std::size_t shown_text(std::span<const std::uint8_t> raw, char* out) noexcept {
  std::size_t n = 0;
  while (!raw.empty()) {
    const utf8_character c = utf8_at(raw);
    if (c.size == 0 || steers_display(c.code))
      out[n++] = '?';
    else
      for (std::size_t i = 0; i < c.size; ++i)
        out[n++] = static_cast<char>(raw[i]);
    raw = raw.subspan(c.size == 0 ? 1 : c.size);
  }
  return n;
}

} // namespace vtr::mdns::detail
