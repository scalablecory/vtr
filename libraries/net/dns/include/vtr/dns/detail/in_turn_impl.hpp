// The lookup of a resolver that asks silent servers last (server_order.hpp). A coroutine of its
// own: one that asks its servers as they were given has none of it. Part of resolver.hpp,
// which includes it at its end.
#pragma once

#include <vtr/dns/resolver.hpp> // IWYU pragma: keep

namespace vtr::dns {

// Each server is asked `attempts` times, the one that was asked least before the others. So a
// server that is set while the lookup runs comes next, with tries of its own, and one that stays
// is not asked more often for it (RFC 9520 3.1).
template <socket_source Sockets, io::timer_service Timers, std::size_t Slots, class Frames,
          class Streams, class Order>
vtr::task<result> resolver<Sockets, Timers, Slots, Frames, Streams, Order>::ask_in_turn(
    const name& wanted, std::uint16_t type, io::cancel_token stop)
  requires has_order
{
  result out;
  out.type = type;
  const std::uint32_t flushes_before = flushes_;
  question last;
  bool any_failure = false, any_asked = false;
  bool passed_over = false; // a server that no query could be sent to
  bool round_asked = true;  // of this round, whether one could
  time::instant round_began = timers_->now();
  asked_servers mine;
  silent_last::order order{};
  unsigned round = config::max_attempts; // how often each was asked when it began; none has yet
  // "There is none", from a server that stands in for a silent one, while an earlier one is
  // asked once more; `ok` without it.
  result denied;
  denied.code = status::ok;
  std::size_t denied_by = 0;

  for (unsigned asks = 0; !stop.requested(); ++asks) {
    if constexpr (std::is_same_v<Order, silent_last_renewed>)
      order_.look_again();
    const bool others = mine.take(std::span(servers_).first(server_count_));
    if (mine.count == 0) { // they are gone, and with them what they said
      out.code = status::no_servers;
      co_return out;
    }
    if (others && denied.code != status::ok)
      break;
    std::size_t at = 0;
    if (denied.code != status::ok) {
      const auto earlier = order_.worth_another(denied_by, mine.times, config::max_attempts);
      if (!earlier)
        break;
      at = *earlier;
    } else {
      const unsigned least = mine.least();
      if (others || least != round) {
        // A round of which no query could leave takes its time all the same: who asks again
        // at once would else never stop.
        if (!round_asked && !others)
          co_await wait_out(round_began + (round == 0 ? cfg_.timeout : later_wait()), stop);
        if (least >= cfg_.attempts)
          break;
        round = least;
        round_asked = false;
        round_began = timers_->now();
        order = order_.round(mine.count, timers_->now());
      }
      at = mine.first_with(least, order);
    }
    // Servers that change for ever do not keep a lookup for ever.
    if (asks == max_servers * config::max_attempts)
      break;
    ++mine.times[at];
    const time::duration wait = round == 0 ? cfg_.timeout : later_wait();
    auto r = co_await ask(last, mine.each[at], wanted, type, wait, stop);
    if (r.kind == outcome::answer) {
      if (r.answer.code != status::ok && (order_.stands_in(at) || passed_over)) {
        denied = r.answer;
        denied_by = at;
        continue;
      }
      if (last.flushes == flushes_)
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
