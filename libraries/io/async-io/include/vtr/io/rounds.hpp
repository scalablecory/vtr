// What a server asks of a timer service beyond timer_service, when it is there: to let the tasks
// that are ready run before it sends, so that what they write shares packets with what is there.
// exec::executor has both calls.
#pragma once

#include <concepts>

namespace vtr::io {

// A timer service that runs the tasks too: it says whether any is ready, and `co_await yield()`
// goes on when all of these have had a turn. A server of streaming handlers takes rounds with one
// and none with another, in silence, so a program that puts a server together says
// `static_assert(io::gives_rounds<Timers>)`.
template <class Timers>
concept gives_rounds = requires(Timers& t) {
  { t.has_ready() } -> std::convertible_to<bool>;
  t.yield();
};

} // namespace vtr::io
