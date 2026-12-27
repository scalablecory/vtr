// The places of a zoned display's zones and scan code on a screen (zoned_sink.hpp), which
// the sink's layout (zoned_draw.cpp's lay_out) and zoned_config::valid (zoned_sink.cpp) both
// compute. Mirrored in tools/test-runner/screen_text.py's zoned_layout and read_code: change
// both.
#pragma once

#include <array>
#include <cstdint>
#include <vtr/canvas/surface.hpp>
#include <vtr/canvas/zoned_sink.hpp>

namespace vtr::canvas::detail {

// Where the zones and the code go on a screen of a given size.
struct zoned_places {
  std::int32_t scale = 1;
  std::int32_t waterfall_end = 0; // the waterfall's bottom, its rule included
  // Each zone's area, and the pixels its body gives up at its right for the code's corner
  // inside it.
  std::array<rect, max_zones> zones{};
  std::array<std::int32_t, max_zones> body_cut{};
  // With scan_code, the code's corner (empty without): at the bottom right of the last zone's
  // body when that zone spans its row's height (code_on_panel), else a column at the right of
  // the last row of zones, whose zones stop short of it. `code_whole`: the corner holds the
  // code and its caption; when the row is too short for them, it holds the caption alone.
  rect code{};
  bool code_on_panel = false;
  bool code_whole = false;
};

// The places for `config` on a screen `wide` by `high` pixels.
[[nodiscard]] zoned_places place_zones(const zoned_config& config, std::int32_t wide,
                                       std::int32_t high) noexcept;

// Whether a screen `wide` by `high` holds `config`'s code and its caption whole.
[[nodiscard]] inline bool code_fits(const zoned_config& config, std::int32_t wide,
                                    std::int32_t high) noexcept {
  return place_zones(config, wide, high).code_whole;
}

} // namespace vtr::canvas::detail
