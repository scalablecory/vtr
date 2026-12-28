// The lookup of a resolver that asks silent servers last (server_order.hpp). A coroutine of its
// own: one that asks its servers as they were given has none of it. Part of resolver.hpp,
// which includes it at its end.
#pragma once

#include <vtr/dns/resolver.hpp> // IWYU pragma: keep

namespace vtr::dns {

// How many questions in a row the server of `mine` at `at` has not replied to, as far as is
// known. `order_` may know of more than this lookup's, or have forgotten those, and `servers_`
// may be others than `mine` while the lookup waits.
template <socket_source Sockets, io::timer_service Timers, std::size_t Slots, class Frames,
          class Streams, class Order>
unsigned
resolver<Sockets, Timers, Slots, Frames, Streams, Order>::owed_by(const asked_servers& mine,
                                                                  std::size_t at) const noexcept
  requires has_order
{
  const std::size_t known = place_of(mine.each[at]);
  const unsigned owed = known < server_count_ ? order_.owed_by(known) : 0;
  return std::max(owed, mine.last[at] == asked_servers::came::silence ? 1u : 0u);
}

// Whether one before the server at `at` may know more than it, but has not said so.
template <socket_source Sockets, io::timer_service Timers, std::size_t Slots, class Frames,
          class Streams, class Order>
bool resolver<Sockets, Timers, Slots, Frames, Streams, Order>::stands_in(
    const asked_servers& mine, std::size_t at) const noexcept
  requires has_order
{
  for (std::size_t i = 0; i < at; ++i)
    if (mine.last[i] == asked_servers::came::unsent || owed_by(mine, i) != 0)
      return true;
  return false;
}

// The first before the server at `at` that is worth asking once more: it has missed one question,
// perhaps for a lost packet. `mine.count` when there is none.
template <socket_source Sockets, io::timer_service Timers, std::size_t Slots, class Frames,
          class Streams, class Order>
std::size_t resolver<Sockets, Timers, Slots, Frames, Streams, Order>::worth_another(
    const asked_servers& mine, std::size_t at) const noexcept
  requires has_order
{
  for (std::size_t i = 0; i < at; ++i)
    if (owed_by(mine, i) == 1 && mine.times[i] < config::max_attempts)
      return i;
  return mine.count;
}

// Each server is asked `attempts` times, the one that was asked least before the others. So a
// server that is set while the lookup runs comes next, with tries of its own, and one that stays
// is not asked more often for it (RFC 9520 3.1).
template <socket_source Sockets, io::timer_service Timers, std::size_t Slots, class Frames,
          class Streams, class Order>
vtr::task<result> resolver<Sockets, Timers, Slots, Frames, Streams, Order>::ask_in_turn(
    const name& wanted, std::uint16_t type, io::cancel_token stop)
  requires has_order
{
  using came = typename asked_servers::came;
  result out;
  out.type = type;
  const std::uint32_t flushes_before = flushes_;
  question last;
  bool any_failure = false, any_asked = false;
  bool round_asked = true;   // of this round, whether a query could be sent to one
  bool round_silence = true; // and whether one did not reply
  time::instant round_began = timers_->now();
  asked_servers mine;
  silent_last::order order{};
  unsigned round = config::max_attempts; // how often each was asked when it began; none has yet
  // "There is none", from a server that stands in for a silent one; `ok` without it. An earlier
  // one is then asked once more, unless the servers are others since.
  result denied;
  denied.code = status::ok;
  std::size_t denied_by = max_servers;

  for (unsigned asks = 0; !stop.requested(); ++asks) {
    if constexpr (std::is_same_v<Order, silent_last_renewed>)
      order_.look_again();
    // Without any now, it goes on with those that it has: the network may be back before it ends.
    const bool others = server_count_ != 0 && mine.take(std::span(servers_).first(server_count_));
    if (mine.count == 0) { // they went before the first question
      out.code = status::no_servers;
      co_return out;
    }
    if (others) { // a new one may know the name, and one that stays says it again
      denied_by = max_servers;
      denied.code = status::ok;
    }
    std::size_t at = 0;
    if (denied_by != max_servers) {
      at = worth_another(mine, denied_by);
      if (at == mine.count)
        break;
    } else {
      const unsigned least = mine.least();
      if (others || least != round) {
        // A round of which no query could leave takes its time all the same: who asks again
        // at once would else never stop.
        if (!round_asked && !others)
          co_await wait_out(round_began + (round == 0 ? cfg_.timeout : later_wait()), stop);
        if (least >= cfg_.attempts || (!round_silence && !others))
          break;
        round = least;
        round_asked = round_silence = false;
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
      if (r.answer.code != status::ok && stands_in(mine, at)) {
        denied = r.answer;
        denied_by = at;
        mine.last[at] = came::reply_of_no_use;
        continue;
      }
      if (last.flushes == flushes_ && server_count_ != 0) // it may be one that is not there now
        store(wanted, type, r.answer);
      co_return r.answer;
    }
    if (r.kind == outcome::no_resources) { // answered at once (decision 0124 item 3)
      out.code = status::no_resources;
      co_return out;
    }
    mine.last[at] = r.kind == outcome::failure ? came::reply_of_no_use
                    : r.asked                  ? came::silence
                                               : came::unsent;
    any_failure |= r.kind == outcome::failure;
    any_asked |= r.asked;
    round_asked |= r.asked || r.kind == outcome::failure;
    round_silence |= r.kind == outcome::timeout;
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
