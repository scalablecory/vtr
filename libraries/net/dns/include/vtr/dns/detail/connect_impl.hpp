// The bodies of the dual-stack dns::connector's racing connect (connect.hpp, RFC 8305):
// the driver of happy_eyeballs.hpp's decisions, and its lookup and attempt children
// (race.hpp). Included at the end of connect.hpp.
#pragma once

#include <exception>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/dns/connect.hpp>

namespace vtr::dns {

template <class Resolver, connect_streams Streams, io::timer_service Timers, class Frames>
template <class... Context>
vtr::task<connection<typename Streams::stream_type, typename Streams::endpoint_type>>
connector<Resolver, Streams, Timers, Frames>::connect(const char* host, std::uint16_t port,
                                                      io::cancel_token stop, Context... context)
  requires(dual && sizeof...(Context) <= 1)
{
  ++stats_.lookups;
  race r(race_cfg_, port, cfg_.valid() && race_cfg_.valid(), stop);
  // RFC 8305 3: AAAA asked first, A at once after it.
  detail::race_start(r, lookup(r, host, happy_eyeballs::aaaa, context...));
  detail::race_start(r, lookup(r, host, happy_eyeballs::a, context...));
  for (;;) {
    r.wake.reset(); // what woke the wait is in the decisions now
    if (r.failure || r.refused || r.end.token().requested())
      break;
    const happy_eyeballs::step step = r.eyes.next(timers_->now());
    if (step.what == happy_eyeballs::step::done)
      break;
    if (step.what == happy_eyeballs::step::start) {
      ++r.out.attempts;
      ++stats_.attempts;
      detail::race_start(r, attempt(r, step.to));
      continue;
    }
    const time::instant until =
        step.what == happy_eyeballs::step::wait_until ? step.at : timers_->now() + idle_wait;
    (void)co_await timers_->sleep_until(until, r.wake.token());
  }
  // Every other attempt and a lookup still asked are canceled, then reclaimed: the
  // connect returns once each child has ended.
  r.end.source().request_cancel();
  while (r.live > 0) {
    r.wake.reset();
    (void)co_await timers_->sleep_until(timers_->now() + idle_wait, r.wake.token());
  }
  if (r.failure)
    std::rethrow_exception(std::exchange(r.failure, nullptr));
  if (r.refused)
    vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
  settle(r, stop);
  co_return std::move(r.out);
}

template <class Resolver, connect_streams Streams, io::timer_service Timers, class Frames>
template <class... Context>
detail::race_child connector<Resolver, Streams, Timers, Frames>::lookup(race& r, const char* host,
                                                                        std::size_t index,
                                                                        Context... context) {
  const result answer = co_await resolve_in(
      host, index == happy_eyeballs::aaaa ? type_aaaa : type_a, r.end.token(), context...);
  r.eyes.answered(index, answer, timers_->now());
}

template <class Resolver, connect_streams Streams, io::timer_service Timers, class Frames>
detail::race_child connector<Resolver, Streams, Timers, Frames>::attempt(race& r,
                                                                         endpoint_type to) {
  io::linked_cancel_source src(r.end.token());
  typename Timers::deadline dl(*timers_, src.source(), timers_->now() + cfg_.attempt_timeout);
  auto made = co_await streams_->connect(to, src.token());
  if (made && !r.eyes.won()) { // the connect cancels the others once it wakes (RFC 8305 5)
    r.out.stream.emplace(std::move(*made));
    r.out.peer = to;
  } else if (made) {
    made->close(); // a loser that connected before its cancel took effect
  } else if (!r.eyes.won()) {
    ++stats_.attempt_failures;
    if (src.token().requested() && !r.end.token().requested())
      ++stats_.attempt_timeouts;
  }
  r.eyes.attempt_ended(made.has_value());
}

template <class Resolver, connect_streams Streams, io::timer_service Timers, class Frames>
void connector<Resolver, Streams, Timers, Frames>::settle(race& r, io::cancel_token stop) noexcept {
  if (r.eyes.won()) {
    r.out.status = connect_status::connected;
    return;
  }
  if (r.eyes.found() == 0)
    ++stats_.lookup_failures;
  if (stop.requested()) {
    r.out.status = connect_status::canceled;
  } else if (r.eyes.found() == 0) {
    const std::array<status, 2> codes{r.eyes.code(happy_eyeballs::aaaa),
                                      r.eyes.code(happy_eyeballs::a)};
    r.out.status = lookups_status(codes, stop);
  } else {
    r.out.status = connect_status::connect_failed;
  }
}

} // namespace vtr::dns
