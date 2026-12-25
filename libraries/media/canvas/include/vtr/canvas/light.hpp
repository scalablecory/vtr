// Linear light for the canvas's blending: an sRGB channel's code (IEC 61966-2-1, its
// transfer function) as a 16-bit linear value and back, through two tables made at compile
// time, and the mix of two colours by a coverage in linear light.
//
// Why linear light: what the canvas blends is coverage, the share of a pixel an edge
// covers (an arc's rim, a rounded corner) or a glow's falloff, and light from two
// surfaces adds in proportion to their areas. Mixed in the sRGB codes, a pixel half covered
// by a light stroke on a dark ground comes out darker than half its light, so thin bright
// shapes look thinner and their rims rope. Oklab is the space for choosing colours that look
// evenly spaced (vtr::theme mixes its roles there, at compile time); it is not a model of
// light adding, and would brighten the rim of a dark shape on a light ground instead.
//
// The tables: linear_of (256 entries of 16 bits) and srgb_of (1024 entries, indexed by a
// linear value's top 10 bits), which srgb_code refines by a few comparisons against linear_of
// to the code nearest the whole value. A code goes through both unchanged (the test checks
// all 256). A program that blends nothing holds neither.
#pragma once

#include <array>
#include <cstdint>
#include <vtr/fmath/fmath.hpp>

namespace vtr::canvas {

namespace detail {
// The sRGB decoding of `code` (0 to 255) as a linear value 0 to 65535, rounded.
consteval std::uint16_t decode_srgb(unsigned code) noexcept {
  const double c = code / 255.0;
  const double linear = c <= 0.04045 ? c / 12.92 : fmath::pow((c + 0.055) / 1.055, 2.4);
  return static_cast<std::uint16_t>(linear * 65535.0 + 0.5);
}
consteval std::array<std::uint16_t, 256> make_linear() noexcept {
  std::array<std::uint16_t, 256> out{};
  for (unsigned c = 0; c < 256; ++c)
    out[c] = decode_srgb(c);
  return out;
}
} // namespace detail

// An sRGB code's linear value, 0 to 65535.
inline constexpr std::array<std::uint16_t, 256> linear_of = detail::make_linear();

namespace detail {
// Whether `linear` is nearer code + 1's linear value than code's (a tie stays at code).
constexpr bool nearer_above(unsigned code, unsigned linear) noexcept {
  return code < 255 && linear_of[code] + linear_of[code + 1] < 2 * linear;
}
// For each 10-bit step of linear light, the code nearest the step's lowest value (step * 64):
// the nearest code of any value in the step is this one or a few above it.
consteval std::array<std::uint8_t, 1024> make_srgb() noexcept {
  std::array<std::uint8_t, 1024> out{};
  unsigned code = 0;
  for (unsigned step = 0; step < 1024; ++step) {
    while (nearer_above(code, step * 64))
      ++code;
    out[step] = static_cast<std::uint8_t>(code);
  }
  return out;
}
} // namespace detail

// The sRGB code nearest a linear value's lowest value in its step of 64 (srgb_of[linear >>
// 6]); srgb_code refines it to the value's own nearest code.
inline constexpr std::array<std::uint8_t, 1024> srgb_of = detail::make_srgb();

namespace detail {
// The most codes above srgb_of's that a value in one step can be nearer: srgb_code's steps.
// The nearest code only grows with the value, so each step's last value is its farthest.
consteval unsigned most_steps_up() noexcept {
  unsigned most = 0;
  for (unsigned step = 0; step < 1024; ++step) {
    const unsigned linear = step * 64 + 63;
    unsigned code = srgb_of[step], up = 0;
    while (nearer_above(code, linear)) {
      ++code;
      ++up;
    }
    most = up > most ? up : most;
  }
  return most;
}
inline constexpr unsigned srgb_steps_up = most_steps_up();
} // namespace detail

// The sRGB code whose linear value is nearest `linear` (0 to 65535; a tie takes the lower).
[[nodiscard]] constexpr std::uint8_t srgb_code(unsigned linear) noexcept {
  unsigned code = srgb_of[linear >> 6];
  for (unsigned i = 0; i < detail::srgb_steps_up; ++i)
    code += detail::nearer_above(code, linear) ? 1u : 0u;
  return static_cast<std::uint8_t>(code);
}

// `under` with `over` laid on it at `coverage` (0: none, 255: all), each channel mixed in
// linear light; colours are 0xRRGGBB. Coverage 0 gives `under` and 255 `over` exactly.
[[nodiscard]] constexpr std::uint32_t mix_light(std::uint32_t under, std::uint32_t over,
                                                unsigned coverage) noexcept {
  if (coverage == 0)
    return under;
  if (coverage >= 255)
    return over;
  std::uint32_t out = 0;
  for (int shift = 0; shift <= 16; shift += 8) {
    const int a = linear_of[(under >> shift) & 0xffu];
    const int b = linear_of[(over >> shift) & 0xffu];
    const int linear = a + ((b - a) * static_cast<int>(coverage) + (b >= a ? 127 : -127)) / 255;
    out |= std::uint32_t{srgb_code(static_cast<unsigned>(linear))} << shift;
  }
  return out;
}

} // namespace vtr::canvas
