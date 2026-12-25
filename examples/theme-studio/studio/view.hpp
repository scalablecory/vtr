// The page as somebody else sees it: each color of it, the field's too, goes through here.
//
// What a color-blind person sees of a strong color is often beyond what a screen has. A clip, as
// theme::seen_by has it for its measures, stops a channel at 0, and in a field of colors that is
// an edge that nobody's eyes have, and it makes the color brighter. Here a color comes near the
// screen's limit slowly instead, along the line to the gray of its luminance, which it keeps. A
// color at the limit itself loses about a tenth of its strength for that.
#pragma once

#include <vtr/color/gamut.hpp>
#include <vtr/color/vision.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/theme/hex.hpp>

namespace studio {

// A color that a screen of `Space` shows, as `who` sees it there.
template <class Space, class From>
[[nodiscard]] vtr::color::color<Space, double> seen_on(const From& shown,
                                                       vtr::theme::vision who) noexcept {
  namespace color = vtr::color;
  auto light = color::convert<typename Space::parent>(color::color_cast<double>(shown));
  if (who == vtr::theme::vision::normal)
    return color::convert<Space>(light);
  light = color::simulate(light, who);
  const double gray = color::luminance(light);
  if (gray <= 0 || gray >= 1)
    return color::convert<Space>(color::clip(light));
  // How far it is from the gray of its lightness, where 1 is the limit: to the eighth power, so
  // that a color far from the limit stays as it is.
  double far = 0;
  for (const double part : light.c) {
    const double out = part < gray ? (gray - part) / gray : (part - gray) / (1 - gray);
    const double twice = out * out, four = twice * twice;
    far += four * four;
  }
  using vtr::fmath::sqrt;
  const double kept = 1 / sqrt(sqrt(sqrt(1 + far)));
  for (double& part : light.c)
    part = gray + (part - gray) * kept;
  return color::convert<Space>(color::clip(light));
}

} // namespace studio
