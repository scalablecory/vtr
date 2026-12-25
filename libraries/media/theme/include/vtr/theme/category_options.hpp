// What the colors of a set of equal rank have in common (categories.hpp, and the rules
// `categories` and `distinct` of rule.hpp).
#pragma once

namespace vtr::theme {

// Every member can be left out: categories({.chroma = 0.08}).
struct category_options {
  double lightness = 0;  // 0 for the usual: 0.7, or what suits the mode of a theme
  double chroma = 0.13;  // the most; sRGB's weakest hue at this lightness may allow less
  double stagger = 0;    // of lightness, up and down; 0 for one, below 0 for what `distinct` has
  double first_hue = -1; // below 0 for the usual: a blue, or the hue of a theme's brand
  double clear_of = 18;  // degrees kept from the hue of each color to avoid
  // The Oklab difference that the check of a theme asks between each two, to every vision;
  // below 0 for the usual (least_between, for_everyone).
  double least_apart = -1;

  // The options with nothing left open. A `wide` set may have lightnesses farther apart: beside
  // four statuses, someone without red or green cones finds three more colors only then.
  [[nodiscard]] constexpr category_options settled(double usual_lightness, double usual_hue,
                                                   bool wide = false) const noexcept {
    constexpr double usual_stagger = 0.05, wide_stagger = 0.11;
    category_options out = *this;
    if (stagger < 0)
      out.stagger = wide ? wide_stagger : usual_stagger;
    if (lightness <= 0)
      out.lightness = usual_lightness;
    if (first_hue < 0)
      out.first_hue = usual_hue;
    return out;
  }
  // Whether the check looks at `count` colors with every vision. Hue alone cannot give that
  // for more than four with one lightness: those are checked with normal vision, and a remark
  // says that each needs a label or a shape.
  [[nodiscard]] constexpr bool for_everyone(int count) const noexcept {
    constexpr int most_level = 4;
    return stagger != 0 || count <= most_level || least_apart >= 0;
  }
  // The difference between each two that a set should have, and what the check asks of `count`:
  // less of more than six, where a remark says when it is below what it should be.
  [[nodiscard]] constexpr double wanted_between() const noexcept {
    constexpr double usual = 0.03;
    return least_apart >= 0 ? least_apart : usual;
  }
  [[nodiscard]] constexpr double least_between(int count) const noexcept {
    constexpr int many = 6;
    constexpr double of_many = 0.02;
    return least_apart < 0 && count > many ? of_many : wanted_between();
  }
};

} // namespace vtr::theme
