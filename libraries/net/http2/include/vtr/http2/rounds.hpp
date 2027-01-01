// What http2's server asks of a timer service beyond io::timer_service, when it is there: to let
// the tasks that are ready run before it sends. exec::executor has both calls.
#pragma once

#include <vtr/io/rounds.hpp>

namespace vtr::http2 {

// io::gives_rounds. With such a timer service, streaming handlers that are ready again at once
// share packets (server.hpp); with another they don't, in silence, so a program that puts a server
// together says `static_assert(http2::gives_rounds<Timers>)`.
template <class Timers>
concept gives_rounds = io::gives_rounds<Timers>;

} // namespace vtr::http2
