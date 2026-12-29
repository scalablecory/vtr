// Where a Pico 2's text goes: `say`, `print`, and the last words of a panic (decision 0276). A
// program that wants to be heard puts `usb_text` in its list (usb_text.hpp), or `text<0>`
// (text.hpp).
#pragma once

#include <cstddef>
#include <initializer_list>
#include <string_view>
#include <type_traits>

namespace vtr::pico2 {

// Null, and text is dropped, until a part that takes it has started. Whoever calls it may use the
// memory of `text` again when it returns. It works from a panic too, waits a bounded time, and does
// not panic itself. Whether the text is out by then is the part's: `text<0>` has sent it, and
// `usb_text` may keep it for a reader who comes later.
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
// One line of several pieces, texts all of them: `say("The room has ", degrees, " degrees.")`,
// where degrees is `vtr::charconv::fixed(21.5, 1)`. A whole number is `charconv::digits(n)`.
template <class... Piece>
  requires(sizeof...(Piece) > 1)
void say(const Piece&... pieces) noexcept {
  static_assert((std::is_convertible_v<const Piece&, std::string_view> && ...),
                "say takes texts: vtr::charconv::digits(n) and fixed(x, 1) make one of a number");
  if constexpr ((std::is_convertible_v<const Piece&, std::string_view> && ...)) {
    if (console == nullptr)
      return;
    for (const std::string_view one : {std::string_view(pieces)...})
      if (!one.empty())
        console(one.data(), one.size());
    console("\n", 1);
  }
}

} // namespace vtr::pico2
