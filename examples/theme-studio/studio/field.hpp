// The field of colors that a person drags through: the hue runs from left to right, the lightness
// from the top down, and each place has a strong chroma, or a part of it.
//
// How strong depends on the screen. The strongest that sRGB or Display P3 has at a hue and a
// lightness is no picture to look at: at the hue of pure blue it nearly jumps, and it has creases
// at red and at green. So the field shows a chroma of its own, its edge: never more than the
// screen's limit, and without a line anywhere. The hue axis has more room where the limit is
// steep, so that blue is still blue there. What lies between the edge and the limit is chosen by
// the strength (`pull`), which goes on to the limit itself.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include <vtr/theme/hex.hpp>

namespace studio {

namespace theme = vtr::theme;

// What the screen can show.
enum class screen { srgb, p3 };

// A place among the colors, as a person moves through them. `strength` is a part of the field's
// edge there: 1 is what the field shows at full strength, and more goes towards the limit.
struct spot {
  double hue = 0, lightness = 0, strength = 0;
};

class color_field {
public:
  static constexpr int wide = 300, high = 90;
  static constexpr double top = 0.98, bottom = 0.14; // the lightness of its first and last rows

  // The hue at a part of the width, 0 to 1, and the way back.
  [[nodiscard]] static double hue_at(double x) noexcept;
  [[nodiscard]] static double place_of(double hue) noexcept;
  [[nodiscard]] static double lightness_at(double y) noexcept { return top - (top - bottom) * y; }

  // The strongest chroma that the screen shows, and whether it shows a color: both to within a
  // difference that no eye sees.
  [[nodiscard]] static double limit(screen on, double lightness, double hue) noexcept;
  [[nodiscard]] static bool shows(screen on, const theme::tone& wanted) noexcept;
  // The sRGB color for one that sRGB may not have, by color::gamut_map.
  [[nodiscard]] static theme::hex nearest(const theme::tone& wanted) noexcept;
  // The chroma of the field at full strength. The first call for a screen works all of them out,
  // some hundredths of a second.
  [[nodiscard]] double edge(screen on, double lightness, double hue) noexcept;

  // The color at a spot, and the spot of a color.
  [[nodiscard]] theme::tone color_at(screen on, const spot& at) noexcept;
  [[nodiscard]] spot spot_of(screen on, const theme::tone& color) noexcept;
  // The strength as a part of the screen's limit, 0 to 1, as a slider has it, and the way back.
  [[nodiscard]] double part_of_limit(screen on, const spot& at) noexcept;
  [[nodiscard]] double pull(screen on, double lightness, double hue, double part) noexcept;

  // The pixels at a strength of 0 to 1, red, green, blue and 255, in sRGB or in Display P3: one
  // of each `step` in a row, and of each `step` rows one. `out` has room for them.
  void draw(screen on, double strength, int step, std::span<std::uint8_t> out) noexcept;

  // How far the field at that strength is inside sRGB at a sample of a P3 field: below 0 it shows
  // what sRGB does not have.
  [[nodiscard]] double inside_srgb(double strength, int column, int row) noexcept;

private:
  void fill(screen on) noexcept;

  float edge_[2][high][wide]{};
  float srgb_limit_[high][wide]{};
  bool filled_[2]{};
};

} // namespace studio
