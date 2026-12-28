// Where a Pico 2's text goes: `say`, `print`, and the last words of a panic (decision 0276). A
// program that wants to be heard puts `text<0>` in its list (text.hpp).
#pragma once

#include <cstddef>

namespace vtr::pico2 {

// Null, and text is dropped, until a part that takes it has started. It writes all of `text`
// before it returns, also from a panic, waits a bounded time for a wire that does not move, and
// does not panic itself.
using text_sink = void (*)(const char* text, std::size_t size) noexcept;
// That part's start() sets it, and the part's end makes it null.
inline constinit text_sink console = nullptr;

// One line of text, on the board and on a simulated one. Nothing without a `text` in the list.
inline void say(const char* line) noexcept {
  if (console == nullptr)
    return;
  console(line, __builtin_strlen(line));
  console("\n", 1);
}

} // namespace vtr::pico2
