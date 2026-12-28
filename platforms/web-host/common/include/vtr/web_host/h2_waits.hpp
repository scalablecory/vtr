// What an HTTP/2 response waits on, in the event log (decision 0244 amendment A4,
// http2::window_wait): a response the peer's flow control holds back waits for the stream's
// or the connection's window until the server resets it (server_config::window_timeout).
// request_log.hpp's logged_handler hands each wait the server tells it to
// h2_window_waiting, by argument-dependent lookup on the host's events (event_log.hpp's
// host_events, which includes this header). It goes on the request's operation, whose end
// the connection holds until the response is written (delivery.hpp's deliveries::holding);
// a request whose end is not held (a streaming handler still running) gets none. A wait
// aside: /log and the display show it, the console does not.
#pragma once

#include <cstdint>
#include <utility>
#include <vtr/log/logger.hpp>
#include <vtr/web_host/delivery.hpp>

namespace vtr::web_host {

// `conn`'s stream `stream` waits as `wait` (an http2::window_wait) says, until wait.until.
template <class Events, class Wait>
void h2_window_waiting(Events& events, const connection_watch& conn, std::uint32_t stream,
                       const Wait& wait) noexcept {
  held_request* const held = events.deliveries().holding(conn, stream);
  if (held == nullptr)
    return;
  auto op = events.template resumed<log::cat::http>(held->op);
  if (wait.connection)
    op.template wait<"connection's window">(wait.until);
  else
    op.template wait<"stream's window">(wait.until);
  held->op = Events::parts_of(std::move(op));
}
// The wait's end, when a DATA frame of the stream goes again: the display drops the wait at
// once (log's `waited`); /log's feed keeps no line of it (log_feed_sink).
template <class Events>
void h2_window_waiting(Events& events, const connection_watch& conn, std::uint32_t stream,
                       wait_resumed /*end*/) noexcept {
  held_request* const held = events.deliveries().holding(conn, stream);
  if (held == nullptr)
    return;
  auto op = events.template resumed<log::cat::http>(held->op);
  op.waited();
  held->op = Events::parts_of(std::move(op));
}

} // namespace vtr::web_host
