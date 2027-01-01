// What http2's server asks of a timer service beyond io::timer_service, when it is there: to let
// the tasks that are ready run before it sends. exec::executor has both calls.
#pragma once

#include <concepts>

namespace vtr::http2 {

// A timer service that runs the tasks too: it says whether any is ready, and `co_await yield()`
// goes on when all of these have had a turn. With one, streaming handlers that are ready again at
// once share packets (server.hpp); with another they don't, in silence, so a program that puts a
// server together says `static_assert(http2::gives_rounds<Timers>)`.
template <class Timers>
concept gives_rounds = requires(Timers& t) {
  { t.has_ready() } -> std::convertible_to<bool>;
  t.yield();
};

} // namespace vtr::http2
