// Colors as people write them: 0x1f78b5 in code, "#1f78b5" in a style sheet. The six
// digits are red, green and blue in sRGB, 8 bits each; `vtr::charconv` reads and writes them.
//
//   using namespace vtr::color::literals;
//   constexpr auto brand = 0x1f78b5_srgb;      // color<srgb>
//   puts(to_hex(brand).c_str());               // #1f78b5
//   if (auto c = parse_hex(typed)) use(*c);    // "#1f78b5", "1f78b5", "#17b", any case
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include <vtr/charconv/hex.hpp>
#include <vtr/color/format.hpp>
#include <vtr/color/space.hpp>

namespace vtr::color {

// The text "#rrggbb", held by value.
struct hex_text {
  char text[8]{'#', '0', '0', '0', '0', '0', '0', '\0'};

  [[nodiscard]] constexpr const char* c_str() const noexcept { return text; }
  [[nodiscard]] constexpr std::string_view view() const noexcept { return {text, 7}; }
  constexpr operator std::string_view() const noexcept { return view(); }
};

// 0xrrggbb as text; bits above the low 24 are ignored.
[[nodiscard]] constexpr hex_text to_hex(std::uint32_t rrggbb) noexcept {
  hex_text out;
  charconv::format_hex(rrggbb & 0xffffff, std::span<char>(out.text).subspan(1, 6), 6);
  return out;
}

// A color rounded to 8 bits a channel, as text. A channel outside 0 to 1 is cut off, as
// encode does; gamut_map first keeps the hue.
template <class T>
[[nodiscard]] constexpr hex_text to_hex(const color<srgb, T>& shown) noexcept {
  return to_hex(encode<b8g8r8x8>(shown));
}

// 0xrrggbb from "#rrggbb" or "#rgb" (each digit doubled, as in CSS), with or without the
// '#', in either case. Anything else, spaces included, is no color.
[[nodiscard]] constexpr std::optional<std::uint32_t>
parse_hex_code(std::string_view text) noexcept {
  if (!text.empty() && text.front() == '#')
    text.remove_prefix(1);
  if (text.size() != 6 && text.size() != 3)
    return std::nullopt;
  const auto code = charconv::hex_to_integer<std::uint32_t>(text);
  if (!code)
    return std::nullopt;
  if (text.size() == 6)
    return *code;
  const std::uint32_t spread = (*code & 0xf00) << 8 | (*code & 0x0f0) << 4 | (*code & 0x00f);
  return spread * 0x11; // 0x0r0g0b to 0xrrggbb
}

// The same as a color.
[[nodiscard]] constexpr std::optional<color<srgb>> parse_hex(std::string_view text) noexcept {
  const auto code = parse_hex_code(text);
  if (!code)
    return std::nullopt;
  return decode<b8g8r8x8, srgb>(*code);
}

namespace detail {
// Not constexpr: a constant expression that calls it stops, and its name is the message.
inline void a_color_has_six_digits() {}
} // namespace detail

namespace literals {
// 0x1f78b5_srgb. A number above 0xffffff does not compile.
consteval color<srgb> operator""_srgb(unsigned long long rrggbb) {
  if (rrggbb > 0xffffff)
    detail::a_color_has_six_digits();
  return decode<b8g8r8x8, srgb>(static_cast<std::uint32_t>(rrggbb));
}
} // namespace literals

} // namespace vtr::color
