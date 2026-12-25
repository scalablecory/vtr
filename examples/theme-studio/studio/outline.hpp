// The line where a gamut ends in a field of more colors (field.hpp), as an SVG path.
#pragma once

#include <vtr/theme/finding.hpp>

#include "field.hpp"

namespace studio {

// How far the field is inside the gamut at every second sample; below 0 it is beyond. The columns
// are a circle, as the hues are. A cell is about 2.7 by 2.8 px of the page at its widest.
struct outline {
  static constexpr int step = 2;
  static constexpr int columns = color_field::wide / step, rows = color_field::high / step + 1;

  float inside[rows][columns]{};

  // Reads the field `of` at a strength of 0 to 1.
  void read(color_field& field, screen narrower, screen of, double strength) noexcept;
  // Leaves out the islands of fewer than five cells, some 6 by 6 px, on either side of the
  // line: so small, an outline looks like a fault of the screen.
  void drop_scraps() noexcept;
  // The line, in the field's samples; nothing when all of the field is on one side.
  [[nodiscard]] theme::bounded_text<32768> path() const noexcept;
};

} // namespace studio
