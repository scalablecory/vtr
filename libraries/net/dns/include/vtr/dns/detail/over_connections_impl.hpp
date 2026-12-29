// resolver::ask over kept connections (kept_connections_source): a question to one server, which
// leaves and comes back without this lookup's doing. Whom to ask next, and how often, is the same
// as over UDP (in_turn_impl.hpp). Part of resolver.hpp, which includes it at its end.
#pragma once

#include <vtr/dns/resolver.hpp> // IWYU pragma: keep

namespace vtr::dns {

template <question_source Sockets, io::timer_service Timers, std::size_t Slots, class Frames,
          class Streams, class Order>
template <class W>
auto resolver<Sockets, Timers, Slots, Frames, Streams, Order>::ask(question& last, endpoint server,
                                                                   const name& q,
                                                                   std::uint16_t type,
                                                                   time::duration wait,
                                                                   io::cancel_token stop, W watch)
    -> vtr::task<attempt>
  requires kept_connections_source<Sockets>
{
  attempt out;
  const time::instant asked = timers_->now();
  const time::instant until = asked + wait;
  if (last.socket && last.to == server) {
    last.socket->again();
  } else {
    last.socket.emplace(*sockets_, server, q, type);
    last.to = server;
    last.first_sent = asked;
    last.flushes = flushes_;
  }
  out.asked = true;
  if constexpr (watches<W>)
    watch->waiting(lookup_wait<endpoint>{
        .what = lookup_wait<endpoint>::on::answer, .server = server, .until = until});
  while (!last.socket->is_over() && !stop.requested() && timers_->now() < until) {
    io::linked_cancel_source wake(stop);
    const typename socket_type::waiting here(*last.socket, wake.source());
    co_await io::pause_until(*timers_, until, wake.token());
  }
  const auto known = place_of(server);
  if (last.socket->is_over()) {
    const response* const said = last.socket->answer();
    if (said == nullptr) {
      out.kind = last.socket->ran_short() ? outcome::no_resources : outcome::failure;
    } else {
      if constexpr (has_order)
        if (known < server_count_)
          order_.heard(known);
      if (said->truncated) { // longer than the room for it, and there is no other way to ask
        ++stats_.truncated;
        out.kind = outcome::failure;
      } else {
        out = judge(*said, type, last.first_sent);
      }
    }
    last.socket.reset(); // asked again, it gets a new question
    co_return out;
  }
  // As over UDP: half of the time is enough to call a server silent.
  if constexpr (has_order)
    if (known < server_count_ && timers_->now() >= asked + wait / 2)
      order_.missed(known, timers_->now());
  ++stats_.timeouts;
  co_return out;
}

} // namespace vtr::dns
