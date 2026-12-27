// How the picture mixes two colors: by their numbers, as a browser does, or as light is, by the
// linear values of canvas::linear_of. And the way back from light to a color's number by one step
// of a table, where canvas::srgb_code tries some numbers one after the other.
#pragma once

#include <cstddef>
#include <cstdint>

#include <vtr/canvas/light.hpp>

namespace ink {

// A color as the canvas has its numbers, 0xRRGGBB, in sRGB or Display P3, whose curve is the same;
// and its opacity, 0 to 1.
struct paint {
  std::uint32_t color = 0;
  float strength = 1;
};

// Gives for each linear value, 0 to 65535, what canvas::srgb_code gives. It has no constant data: a
// table is made where it is needed.
class light_codes {
public:
  void make() noexcept {
    for (std::size_t i = 0; i < steps; ++i)
      code_[i] = vtr::canvas::srgb_code(static_cast<unsigned>(i * (65536 / steps)));
    for (std::size_t i = 0; i < 255; ++i)
      twice_middle_[i] = std::uint32_t{vtr::canvas::linear_of[i]} + vtr::canvas::linear_of[i + 1];
    twice_middle_[255] = 1 << 17; // there is no number above it
  }
  [[nodiscard]] std::uint32_t operator()(unsigned light) const noexcept {
    // Two numbers are nowhere nearer to each other than a step is wide: it is this one or the next.
    const std::uint32_t code = code_[light / (65536 / steps)];
    return code + (twice_middle_[code] < 2 * light ? 1 : 0);
  }

private:
  static constexpr std::size_t steps = 4096;
  std::uint32_t twice_middle_[256];
  std::uint8_t code_[steps];
};

// Two colors mixed by their numbers, as a browser does: `share` of `b`.
[[nodiscard]] constexpr std::uint32_t mix_numbers(std::uint32_t a, std::uint32_t b,
                                                  float share) noexcept {
  std::uint32_t out = 0;
  for (int shift = 0; shift <= 16; shift += 8) {
    const auto p = static_cast<float>((a >> shift) & 0xff);
    const auto q = static_cast<float>((b >> shift) & 0xff);
    out |= static_cast<std::uint32_t>(p + (q - p) * share + 0.5f) << shift;
  }
  return out;
}
// Two colors mixed as light is, for a pixel of which `b` covers `share`.
[[nodiscard]] inline std::uint32_t mix_light(const light_codes& code, std::uint32_t a,
                                             std::uint32_t b, float share) noexcept {
  std::uint32_t out = 0;
  for (int shift = 0; shift <= 16; shift += 8) {
    const auto p = static_cast<float>(vtr::canvas::linear_of[(a >> shift) & 0xff]);
    const auto q = static_cast<float>(vtr::canvas::linear_of[(b >> shift) & 0xff]);
    out |= code(static_cast<unsigned>(p + (q - p) * share + 0.5f)) << shift;
  }
  return out;
}
// What a pixel of the color `on` becomes when a shape covers all of it, or `share` of it.
[[nodiscard]] constexpr std::uint32_t painted(std::uint32_t on, const paint& with) noexcept {
  return with.strength >= 1 ? with.color : mix_numbers(on, with.color, with.strength);
}
[[nodiscard]] inline std::uint32_t painted(const light_codes& code, std::uint32_t on,
                                           const paint& with, float share) noexcept {
  const std::uint32_t inside = painted(on, with);
  return share >= 1 ? inside : mix_light(code, on, inside, share);
}

} // namespace ink
