// The field of colors that a person drags through: the hue runs from left to right, the lightness
// from the top down, and each place has a strong chroma, or a part of it.
//
// How strong depends on the screen. The strongest chroma that sRGB has at a lightness nearly
// jumps at the hue of pure blue, and that is seen as an edge in the field. So the field has an
// edge of its own, never more than the screen's limit: beside pure blue it climbs over some
// degrees, and elsewhere it is the limit, so that every other hue is as bright as the screen has
// it. What lies between the edge and the limit is reached by the strength.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include <vtr/theme/hex.hpp>

namespace studio {

namespace color = vtr::color;
namespace theme = vtr::theme;

// What the screen can show.
enum class screen { srgb, p3 };

// A place among the colors, as a person moves through them. `strength` is up to 1 a part of the
// field's edge there, and from 1 to 2 it goes on from the edge to the screen's limit.
struct spot {
  double hue = 0, lightness = 0, strength = 0;
};

class color_field {
public:
  static constexpr int wide = 300, high = 90;
  static constexpr double top = 0.98, bottom = 0.14; // the lightness of its first and last rows

  // The hue at a part of the width, 0 to 1, and the way back: each degree is as wide as another.
  [[nodiscard]] static constexpr double hue_at(double x) noexcept { return 360 * x; }
  [[nodiscard]] static constexpr double place_of(double hue) noexcept { return hue / 360; }
  [[nodiscard]] static constexpr double lightness_at(double y) noexcept {
    return top - (top - bottom) * y;
  }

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
  // A strength's place on a slider, 0 to 1, and the way back: up to `field_end` it has what the
  // field shows, and the rest goes on to the limit.
  static constexpr double field_end = 0.9;
  [[nodiscard]] static constexpr double along(double strength) noexcept {
    return strength < 1 ? strength * field_end : field_end + (strength - 1) * (1 - field_end);
  }
  [[nodiscard]] static constexpr double strength_at(double x) noexcept {
    return x < field_end ? x / field_end : 1 + (x - field_end) / (1 - field_end);
  }

  // The pixels at a strength of 0 to 1, red, green, blue and 255, in sRGB or in Display P3: one
  // of each `step` in a row, and of each `step` rows one, as `who` sees them. `out` has room for
  // them.
  void draw(screen on, double strength, int step, std::span<std::uint8_t> out,
            theme::vision who = theme::vision::normal) noexcept;

  // How far the field at that strength is inside sRGB at a sample of a P3 field: below 0 it shows
  // what sRGB does not have.
  [[nodiscard]] double inside_srgb(double strength, int column, int row) noexcept;

private:
  void fill(screen on) noexcept;

  float edge_[2][high][wide]{}; // for each screen, at each sample
  float soft_[2][high][wide]{}; // the smoothed limit, of which the edge takes a part (edge())
  float srgb_limit_[high][wide]{};
  bool filled_[2]{};
};

} // namespace studio
