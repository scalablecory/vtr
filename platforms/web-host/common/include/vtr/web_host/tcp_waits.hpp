// What a TCP connection's operations wait on, in the event log (decision 0244 amendment A4,
// net::tcp_wait): a fetch's connect waits for the SYN-ACK until its SYN's retransmission timer
// (reports.hpp's fetch_hook_to hands web::fetch_hook's connect_waiting to fetch_connect_waiting),
// and a response that the transport holds unsent waits for the peer's window or for acknowledgments
// (delivery.hpp's deliveries::say_sending, through host_events::request_send_waiting, to
// send_waiting). Each goes on the operation that is live then: the fetch's, the request's. Found by
// argument-dependent lookup on the host's events (event_log.hpp's host_events, which includes this
// header). Wait asides: /log and the display show them, the console does not.
#pragma once

#include <utility>
#include <vtr/log/logger.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web_host/delivery.hpp>

namespace vtr::web_host {

// The fetch `trace` (web::fetch_trace) waits for the SYN-ACK until `until`, on the events'
// clock.
template <class Events, class Trace>
void fetch_connect_waiting(Events& events, Trace& trace, time::instant until) noexcept {
  auto op = events.resume_fetch(trace);
  op.template wait<"SYN-ACK">(until);
  trace.id = op.release().id;
}

// `held`'s response waits in its transport as `wait` says. A wait with no timer armed (the
// window open, nothing in flight yet) says what it waits for alone. `wait.resumed` is its end
// (log's `waited`), which the display reads and /log's feed keeps no line of.
template <class Events>
void send_waiting(Events& events, held_request& held, const send_wait& wait) noexcept {
  auto op = events.template resumed<log::cat::http>(held.op);
  const bool timed = wait.until != time::instant::max();
  if (wait.resumed) // its end: the transport sent more of it
    op.waited();
  else if (wait.window_closed && timed)
    op.template wait<"peer's window">(wait.until);
  else if (wait.window_closed)
    op.template wait<"peer's window">();
  else if (timed)
    op.template wait<"acknowledgment">(wait.until);
  else
    op.template wait<"acknowledgment">();
  held.op = Events::parts_of(std::move(op));
}

} // namespace vtr::web_host
