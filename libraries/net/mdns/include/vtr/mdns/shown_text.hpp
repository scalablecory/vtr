// A stranger's name or text as one that a display, a log or a terminal can show. For a web page
// it is text like any other: what writes the page escapes it, `<` before all.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/dns/message.hpp>

namespace vtr::mdns {

namespace detail {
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
} // namespace detail

// Whether a character does something to a display other than to show itself: a control
// character, the end of a line or paragraph, a change of the direction of writing, or one that
// cannot be seen, with which two names look like one. The joiners U+200C and U+200D are not among
// them: Persian, the scripts of India and pictures of several parts are written with them.
constexpr bool steers_display(std::uint32_t code) noexcept {
  if (code < 0xa0)
    return code < 0x20 || code >= 0x7f;
  return code == 0xad || code == 0x61c || code == 0x180e || code == 0x200b || code == 0x200e ||
         code == 0x200f || (code >= 0x2028 && code <= 0x202e) ||
         (code >= 0x2060 && code <= 0x206f) || code == 0xfeff ||
         (code >= 0xfff9 && code <= 0xfffb) || (code >= 0xe0000 && code <= 0xe0fff);
}

// Writes `raw` to `out` with one question mark for each character that steers_display() and
// each byte that is not UTF-8; returns the length, which is never over raw.size(). No NUL.
constexpr std::size_t shown_text(std::span<const std::uint8_t> raw, char* out) noexcept {
  std::size_t n = 0;
  while (!raw.empty()) {
    const detail::utf8_character c = detail::utf8_at(raw);
    if (c.size == 0 || steers_display(c.code))
      out[n++] = '?';
    else
      for (std::size_t i = 0; i < c.size; ++i)
        out[n++] = static_cast<char>(raw[i]);
    raw = raw.subspan(c.size == 0 ? 1 : c.size);
  }
  return n;
}

// The same for a name of the DNS, "printer.local", with a NUL at its end. `out` has room for
// dns::max_name + 1 characters.
constexpr void shown_name(const dns::name& name, char* out) noexcept {
  std::size_t n = 0;
  for (std::size_t at = 0; at < name.size && name.bytes[at] != 0; at += 1u + name.bytes[at]) {
    if (n != 0)
      out[n++] = '.';
    n += shown_text({name.bytes + at + 1, name.bytes[at]}, out + n);
  }
  out[n] = '\0';
}

} // namespace vtr::mdns
