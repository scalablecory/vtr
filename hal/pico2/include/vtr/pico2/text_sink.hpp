// Where a Pico 2's text goes: `print`, and the last words of a panic (decision 0276). For those
// who write a start-up or a part that takes text; a program puts such a part in its list.
#pragma once

#include <cstddef>

namespace vtr::pico2 {

// Null, and text is dropped, until a part that takes it has started. It is set by that part's
// start() and is null again after its stop(). It writes all of `text` before it returns, also
// from a panic, waits a bounded time for a wire that does not move, and does not panic itself.
using text_sink = void (*)(const char* text, std::size_t size) noexcept;
inline constinit text_sink console = nullptr;

} // namespace vtr::pico2
