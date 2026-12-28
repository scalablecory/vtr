// The lookup of a resolver that asks silent servers last (server_order.hpp). A coroutine of its
// own: one that asks its servers as they were given has none of it. Part of resolver.hpp,
// which includes it at its end.
#pragma once

#include <vtr/dns/resolver.hpp> // IWYU pragma: keep

namespace vtr::dns {

template <socket_source Sockets, io::timer_service Timers, std::size_t Slots, class Frames,
          class Streams, class Order>
template <class W>
vtr::task<result> resolver<Sockets, Timers, Slots, Frames, Streams, Order>::ask_in_turn(
    const name& wanted, std::uint16_t type, io::cancel_token stop, W watch)
  requires has_order
{
  result out;
  out.type = type;
  const std::uint32_t flushes_before = flushes_;
  bool any_failure = false, any_asked = false;
  bool passed_over = false; // a server that no query could be sent to
  bool round_asked = false; // of this round, whether one could
  time::instant round_began = timers_->now();
  time::duration wait = cfg_.timeout;
  std::array<std::uint8_t, max_servers> asked{}; // how often, by this lookup
  silent_last::order order = order_.round(server_count_, timers_->now());
  unsigned round = 0;
  std::size_t next = 0; // in `order`
  // "There is none", from a server that stands in for a silent one, while an earlier one is
  // asked once more; `ok` without it.
  result denied;
  denied.code = status::ok;
  std::size_t denied_by = 0;

  while (!stop.requested()) {
    std::size_t at = 0;
    if (denied.code != status::ok) {
      const auto earlier = order_.worth_another(denied_by, asked, config::max_attempts);
      if (!earlier)
        break;
      at = *earlier;
    } else {
      if (next >= server_count_) {
        // A round of which no query could leave takes its time all the same: who asks again
        // at once would else never stop.
        if (!round_asked)
          co_await wait_out(round_began + wait, stop);
        round_asked = false;
        round_began = timers_->now();
        if (++round >= cfg_.attempts)
          break;
        wait = wait * 2; // saturates
        order = order_.round(server_count_, timers_->now());
        next = 0;
      }
      at = order[next++];
    }
    if (at >= server_count_) // there are fewer now (set_servers)
      break;
    ++asked[at];
    const std::uint32_t flushes = flushes_;
    auto r = co_await ask(servers_[at], wanted, type, wait, stop, watch);
    if constexpr (watches<W>)
      watch->waited();
    if (r.kind == outcome::answer) {
      if (r.answer.code != status::ok && (order_.stands_in(at) || passed_over)) {
        denied = r.answer;
        denied_by = at;
        continue;
      }
      if (flushes == flushes_)
        store(wanted, type, r.answer);
      co_return r.answer;
    }
    if (r.kind == outcome::no_resources) { // answered at once (decision 0124 item 3)
      out.code = status::no_resources;
      co_return out;
    }
    any_failure |= r.kind == outcome::failure;
    any_asked |= r.asked;
    round_asked |= r.asked || r.kind == outcome::failure;
    passed_over |= !r.asked && r.kind == outcome::timeout;
  }
  if (stop.requested()) {
    out.code = status::canceled;
    co_return out;
  }
  if (denied.code != status::ok) {
    denied.expires = timers_->now(); // for this lookup only
    if (flushes_before == flushes_)
      store(wanted, type, denied); // which keeps nothing, and ends a remembered failure
    co_return denied;
  }
  out.code = any_failure ? status::server_failure : status::timed_out;
  if ((any_failure || any_asked) && flushes_before == flushes_)
    remember(wanted, type, out);
  co_return out;
}

} // namespace vtr::dns
