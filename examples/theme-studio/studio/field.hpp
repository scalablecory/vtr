// The field of colors that a person drags through: the hue runs from left to right, the lightness
// from the top down, and each place has a strong chroma, or a part of it.
//
// How strong depends on the gamut that the field ranges over. The strongest chroma that sRGB has
// at a lightness nearly jumps at the hue of pure blue, and that is seen as an edge in the field.
// So the field has an edge of its own, never more than the gamut's limit: beside pure blue it
// climbs over some degrees, and elsewhere it is the limit, so that every other hue is as bright
// as the gamut has it. What lies between the edge and the limit is reached by the strength.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include <vtr/theme/given.hpp>
#include <vtr/theme/hex.hpp>
#include <vtr/theme/shade.hpp>

namespace studio {

namespace color = vtr::color;
namespace theme = vtr::theme;

// The colors that a field ranges over, or that the screen can show: srgb, p3 or rec2020.
using screen = theme::gamut;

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
  // The chroma of the field at full strength.
  [[nodiscard]] double edge(screen on, double lightness, double hue) noexcept;

  // A row of a gamut's field is worked out once, when it is first needed: half a millisecond in a
  // browser. A field that is drawn at a step needs only the rows that it draws. This works out
  // one that is missing, for a page that does so between its frames, and gives how many still are.
  int work_ahead(screen on) noexcept;
  [[nodiscard]] int missing(screen on) const noexcept;

  // The color at a spot, and the spot of a color.
  [[nodiscard]] theme::tone color_at(screen on, const spot& at) noexcept;
  [[nodiscard]] spot spot_of(screen on, const theme::tone& color) noexcept;
  // The color at a spot to give a theme, never one beyond that gamut. One that sRGB has is a hex,
  // unless `finer` asks for more; any other is the color itself, or beside the limit the one of
  // the gamut that no eye tells from it.
  [[nodiscard]] theme::given_color picked(screen on, const spot& at, bool finer = false) noexcept;
  // A strength's place on a slider, 0 to 1, and the way back: up to `field_end` it has what the
  // field shows, and the rest goes on to the limit.
  static constexpr double field_end = 0.9;
  [[nodiscard]] static constexpr double along(double strength) noexcept {
    return strength < 1 ? strength * field_end : field_end + (strength - 1) * (1 - field_end);
  }
  [[nodiscard]] static constexpr double strength_at(double x) noexcept {
    return x < field_end ? x / field_end : 1 + (x - field_end) / (1 - field_end);
  }

  // The pixels of the field `of` at a strength of 0 to 1, red, green, blue and 255, for a screen
  // of sRGB or Display P3, in its own space: one of each `step` in a row, and of each `step` rows
  // one, as `who` sees them. What `shown_on` lacks is as strong there as that screen's own field
  // at its edge. `out` has room for them.
  void draw(screen of, screen shown_on, double strength, int step, std::span<std::uint8_t> out,
            theme::vision who = theme::vision::normal) noexcept;
  // The same for a screen of Rec. 2020: numbers of Display P3, below 0 and above 1 for what P3
  // does not have, and 1.
  void draw_wide(screen of, double strength, int step, std::span<float> out,
                 theme::vision who = theme::vision::normal) noexcept;

  // How far the field `of` at that strength is inside a narrower gamut at a sample: below 0 it
  // shows what that one does not have.
  [[nodiscard]] double inside(screen narrower, screen of, double strength, int column,
                              int row) noexcept;

private:
  void need(screen on, int y) noexcept;
  template <class Take>
  void each_sample(screen of, screen shown_on, double strength, int step, Take take) noexcept;

  static constexpr int kinds = 3;
  float edge_[kinds][high][wide]{}; // for each gamut, at each sample
  float soft_[kinds][high][wide]{}; // the smoothed limit, of which the edge takes a part (edge())
  float limit_[kinds][high][wide]{};
  bool has_[kinds][high]{}; // which rows of the three have been worked out
};

} // namespace studio
