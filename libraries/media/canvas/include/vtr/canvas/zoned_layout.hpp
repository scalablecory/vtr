// The zoned display's layout constants (zoned_sink.hpp): pixel distances at scale 1, which
// zoned_draw.cpp multiplies by the layout's scale. tools/test-runner/screen_text.py reads
// this file (its `constexpr` lines, name and value) to find the parts of a zoned screen from
// its pixels, so the two cannot drift: keep each a plain `inline constexpr std::int32_t NAME
// = VALUE;` line.
#pragma once

#include <cstdint>

namespace vtr::canvas::layout {

// The screen a scale of 1 fits; a larger one draws at the whole number of times it fits.
inline constexpr std::int32_t scale_width = 1280;
inline constexpr std::int32_t scale_height = 720;
// The status bar's height, its bottom rule included.
inline constexpr std::int32_t status_height = 40;
// The status bar's right part, which the host's text never reaches: "N in flight   X% busy
// M served".
inline constexpr std::int32_t status_counts = 400;
// From the status bar down to the first lane: the caption's top, its row, the gap below.
inline constexpr std::int32_t caption_top = 14;
inline constexpr std::int32_t caption_height = 16;
inline constexpr std::int32_t caption_gap = 8;
// Each lane's usual pitch: its share of the waterfall's fixed height.
inline constexpr std::int32_t lane_pitch = 24;
// The waterfall's foot below its last lane's usual pitch (a lane's row is its pitch less 4,
// then the track's margin and the rule): -4 + 10 + 1.
inline constexpr std::int32_t waterfall_foot = 7;
// With zoned_config::scan_code, the corner at the bottom right of the last row of zones,
// which their text stops short of (detail/zoned_places.hpp): its width (the gap before the
// code, then the code), the code's module (its side) and quiet zone (in modules on each
// side); the caption's gap below it, the caption caption_height high.
inline constexpr std::int32_t code_width = 160;
inline constexpr std::int32_t code_module = 4;
inline constexpr std::int32_t code_quiet = 4;
inline constexpr std::int32_t code_caption_gap = 4;
// The screen's side margins, the lanes' name column and the live count's column.
inline constexpr std::int32_t margin = 20;
inline constexpr std::int32_t lane_names = 54;
inline constexpr std::int32_t lane_counts = 64;
// The zones: their top below the waterfall, their foot above the screen's, the gap between.
inline constexpr std::int32_t zones_top = 12;
inline constexpr std::int32_t zones_bottom = 14;
inline constexpr std::int32_t zone_gap = 10;
// A zone's header (from the zone's corner: down, across, its height), and its body's inset
// at the sides and the foot.
inline constexpr std::int32_t zone_header_top = 8;
inline constexpr std::int32_t zone_header_left = 12;
inline constexpr std::int32_t zone_header_height = 22;
inline constexpr std::int32_t zone_inset = 8;
// A zone row's height, and the mark's box at its left.
inline constexpr std::int32_t row_height = 21;
inline constexpr std::int32_t mark_box = 14;
// The strip at a row's left edge that marks it in the newest request's chain (left of the
// mark's box, which starts 4 in).
inline constexpr std::int32_t chain_strip = 3;
// The cells a visitor's row gives "you" at its label column's end: a space, then the word.
inline constexpr std::int32_t you_glyphs = 4;
// A row narrower than this has no start time and the narrow state column (glyphs): a zone
// beside another (at most 599 wide at 1280, scale 1) or beside an 800-wide screen's stacked
// code column (584).
inline constexpr std::int32_t narrow_row_width = 700;
// A row narrower than this but not than narrow_row_width (an 800-wide screen's whole row,
// 744) shows its start to the second, in short_start_glyphs, and the narrow state column,
// so its label keeps 38 glyphs; a wider row, the start to the millisecond in
// start_glyphs.
inline constexpr std::int32_t short_start_width = 900;
inline constexpr std::int32_t start_glyphs = 12;
inline constexpr std::int32_t short_start_glyphs = 9;
inline constexpr std::int32_t wide_state_glyphs = 28;
inline constexpr std::int32_t narrow_state_glyphs = 24;
// A screen narrower than this stacks the zones marked beside: half its row would leave a
// label too few glyphs.
inline constexpr std::int32_t beside_min_width = 1200;

} // namespace vtr::canvas::layout
