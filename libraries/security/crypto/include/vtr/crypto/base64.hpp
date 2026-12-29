// Bytes as base64url (RFC 4648 section 5) without padding, for a token that stands in a URL, a
// header or JSON: 32 random bytes are 43 characters. No branch and no index depends on the bytes.
// The result is not wiped when it dies.
#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <string_view>

namespace vtr::crypto {

// The characters of N bytes, inside the object.
template <std::size_t N>
struct base64url_text {
  std::array<char, (8 * N + 5) / 6> characters;
  [[nodiscard]] constexpr std::string_view view() const noexcept {
    return {characters.data(), characters.size()};
  }
  constexpr operator std::string_view() const noexcept { return view(); }
};

namespace detail {
// The character of `value`, 0 to 63.
constexpr char base64url_digit(unsigned value) noexcept {
  // Each way from the end of one range of characters to the next; `last - value` wraps for what
  // lies behind `last`, and its high bits are ones only then.
  const auto behind = [value](unsigned last, unsigned way) { return ((last - value) >> 8) & way; };
  return static_cast<char>('A' + value + behind(25, 'a' - 'Z' - 1) - behind(51, 'z' - '0' + 1) -
                           behind(61, '9' - '-' + 1) + behind(62, '_' - '-' - 1));
}
} // namespace detail

template <std::size_t N>
  requires(N != std::dynamic_extent)
[[nodiscard]] constexpr base64url_text<N> base64url(std::span<const std::byte, N> bytes) noexcept {
  base64url_text<N> out;
  unsigned held = 0, bits = 0; // of the bytes so far, what no character has yet
  std::size_t at = 0;
  for (const std::byte b : bytes) {
    held = (held << 8) | std::to_integer<unsigned>(b);
    for (bits += 8; bits >= 6; bits -= 6)
      out.characters[at++] = detail::base64url_digit((held >> (bits - 6)) & 63);
  }
  if (bits != 0)
    out.characters[at] = detail::base64url_digit((held << (6 - bits)) & 63);
  return out;
}
template <std::size_t N>
[[nodiscard]] constexpr base64url_text<N>
base64url(const std::array<std::byte, N>& bytes) noexcept {
  return base64url(std::span<const std::byte, N>(bytes));
}

} // namespace vtr::crypto
