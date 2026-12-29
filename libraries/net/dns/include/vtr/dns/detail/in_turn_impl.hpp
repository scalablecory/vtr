// resolver::resolve: a lookup, which asks the servers in turn. Whom it asks next and what it may
// say is next_question.hpp's; the order is the resolver's (server_order.hpp). Part of
// resolver.hpp, which includes it at its end.
#pragma once

#include <vtr/dns/resolver.hpp> // IWYU pragma: keep
// Its helpers, which come before.
#include <vtr/dns/detail/resolver_impl.hpp> // IWYU pragma: keep

namespace vtr::dns {

// Which of a lookup's servers are known as silent now. One that asks them as they were given
// knows no more than it saw itself: for a "no" one missed question is enough there, or a dead
// first server would cost each misspelt name three waits.
template <question_source Sockets, io::timer_service Timers, std::size_t Slots, class Frames,
          class Streams, class Order>
void resolver<Sockets, Timers, Slots, Frames, Streams, Order>::look_who_is_silent(
    asked_servers& mine) const noexcept {
  for (std::size_t i = 0; i < mine.count; ++i) {
    if constexpr (has_order) {
      const std::size_t known = place_of(mine.each[i]);
      mine.of[i].as_silent = known < server_count_ && order_.is_silent(known, timers_->now());
    } else {
      mine.of[i].as_silent = mine.of[i].last == detail::came::silence;
    }
  }
}

// Each server is asked `attempts` times at most, the one that was asked least before the others.
// So a server that is set while the lookup runs comes next, with tries of its own, and one that
// stays is not asked more often for it (RFC 9520 3.1).
template <question_source Sockets, io::timer_service Timers, std::size_t Slots, class Frames,
          class Streams, class Order>
template <class W>
vtr::task<result> resolver<Sockets, Timers, Slots, Frames, Streams, Order>::lookup(
    const char* host, std::uint16_t type, io::cancel_token stop, W watch) {
  using detail::came;
  using step = detail::next_step::kind;
  result out;
  out.type = type;
  name wanted;
  if (!host || !wanted.assign(host) || detail::address_size(type) == 0) {
    out.code = status::bad_name;
    co_return out;
  }
  if (detail::given_address(host, out)) {
    out.expires = timers_->now() + time::seconds(cfg_.max_ttl);
    co_return out;
  }
  if (const auto* e = find(wanted, type); e && timers_->now() < e->answer.expires) {
    out = e->answer;
    out.from_cache = true;
    ++(out.code == status::ok ? stats_.cache_hits
       : is_no(out.code)      ? stats_.negative_hits
                              : stats_.failure_hits);
    co_return out;
  }
  const std::uint32_t flushes_before = flushes_;
  question last;
  asked_servers mine;
  bool any_failure = false, any_asked = false;
  bool round_asked = true; // of this round: whether a query could be sent to one
  time::instant round_began = timers_->now();
  unsigned round = config::max_attempts; // how often each was asked when it began; none has yet
  silent_last::order order{0, 1, 2};

  for (unsigned asks = 0; !stop.requested(); ++asks) {
    if constexpr (std::is_same_v<Order, silent_last_renewed>)
      order_.look_again();
    // Without any now, it goes on with those that it has: the network may be back before it ends.
    const bool others = server_count_ != 0 && mine.take(std::span(servers_).first(server_count_));
    if (mine.count == 0) { // or they went before the first question
      out.code = status::no_servers;
      co_return out;
    }
    if (asks == 0)
      ++stats_.queries;
    look_who_is_silent(mine);
    // Servers that change for ever do not keep a lookup for ever.
    const unsigned attempts = asks < max_servers * config::max_attempts ? cfg_.attempts : 0;
    const auto next = detail::step_after(std::span(mine.of).first(mine.count), attempts);
    if (next.what == step::final_no || next.what == step::given_no) {
      const auto& no = mine.no[next.at];
      const time::instant now = timers_->now();
      const bool for_a_moment = next.what == step::given_no && now < no.expires;
      out.code = no.code;
      out.expires = next.what == step::final_no ? no.expires : now;
      if (no.flushes == flushes_ && server_count_ != 0) {
        if (for_a_moment)
          remember(wanted, type, out, no.expires, static_cast<std::uint8_t>(next.at));
        else
          store(wanted, type, out); // which ends a remembered failure
      }
      co_return out;
    }
    std::size_t at = next.at;
    if (next.what != step::ask_one) {
      const bool ends = next.what == step::failed;
      if (ends || others || next.times != round) {
        // A round of which no query could leave takes its time all the same: who asks again at
        // once would else never stop.
        if (!round_asked && !others)
          co_await wait_out(round_began + (round == 0 ? cfg_.timeout : later_wait()), stop);
        if (ends)
          break;
        round = next.times;
        round_asked = false;
        round_began = timers_->now();
        if constexpr (has_order)
          order = order_.round(mine.count, timers_->now());
      }
      at = mine.first_in(order, next.times, attempts);
    }
    ++mine.of[at].times;
    const time::duration wait = round == 0 ? cfg_.timeout : later_wait();
    if constexpr (has_edns)
      last.opt.wanted = mine.of[at].times == 1;
    auto r = co_await ask(last, mine.each[at], wanted, type, wait, stop, watch);
    if constexpr (has_edns)
      if (mine.of[at].times == 1 && !last.opt.wanted) // ask() asked twice
        ++mine.of[at].times;
    if constexpr (shares_ports)
      if (last.socket) // the server may still reply, and others read it meanwhile
        last.socket->rest();
    if constexpr (watches<W>)
      watch->waited();
    if (r.kind == outcome::no_resources) { // answered at once (decision 0124 item 3)
      out.code = status::no_resources;
      co_return out;
    }
    if (r.kind == outcome::answer)
      doubt_later_ones(mine.each[at]);
    if (r.kind == outcome::answer && r.answer.code == status::ok) {
      if (last.flushes == flushes_ && server_count_ != 0) // it may be one that is not there now
        store(wanted, type, r.answer);
      co_return r.answer;
    }
    round_asked |= r.asked || r.kind != outcome::timeout;
    if (r.kind == outcome::answer) {
      mine.of[at].last = came::said_no;
      mine.no[at] = {r.answer.expires, last.flushes, r.answer.code};
    } else if (r.kind == outcome::failure) {
      mine.of[at].last = came::failure;
      any_failure = true;
    } else if (r.asked) {
      mine.was_silent(at);
      any_asked = true;
    } else {
      mine.of[at].last = came::unsent;
    }
  }
  out.code = stop.requested() ? status::canceled
             : any_failure    ? status::server_failure
                              : status::timed_out;
  // Not when no query left this host: no server has failed then, and the host's own link or
  // address may be back at any moment.
  if (out.code != status::canceled && (any_failure || any_asked) && flushes_before == flushes_)
    remember(wanted, type, out);
  co_return out;
}

} // namespace vtr::dns
