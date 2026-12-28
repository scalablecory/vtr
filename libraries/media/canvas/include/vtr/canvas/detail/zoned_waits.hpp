// What a zoned display's row shows while its live operation waits (zoned_sink.hpp, decision
// 0244 amendment A4): the state column's text, which zoned_draw.cpp's draw_row writes at each
// paint and the canvas tests read; tools/test-runner/screen_text.py reads the drawn text.
#pragma once

#include <cstddef>
#include <span>
#include <string_view>
#include <vtr/time/time.hpp>

namespace vtr::canvas::detail {

// The glyphs a UTF-8 text draws: its bytes less the continuation bytes.
[[nodiscard]] std::size_t glyphs(std::string_view text) noexcept;

// The state column of a live line that waits, into `out`: its state, a middle dot and what
// it waits on, then the time left to its deadline (`left`, when `deadline`) while that is at
// least a millisecond ("probe 2 of 3 · timer, 180 ms left"), so a deadline past and not yet
// resumed reads "timer", never "0 ms" or a negative time; the wait alone when the whole does
// not fit `cells` glyphs (one kept for the live ellipsis). The text written, cut to `out`.
[[nodiscard]] std::string_view waiting_words(std::string_view state, std::string_view wait,
                                             bool deadline, time::duration left, std::size_t cells,
                                             std::span<char> out) noexcept;

} // namespace vtr::canvas::detail
