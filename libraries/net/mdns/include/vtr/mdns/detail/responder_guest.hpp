// The bodies of mdns::responder's member functions for a computer that has another responder
// (vtr/mdns/responder.hpp, which declares them with their contracts, and says there what a
// guest is). Compiled only for an observer with `echo_of`. Part of responder.hpp, which
// includes it after the class; included first, it includes responder.hpp, which then finishes
// this file's definitions.
#pragma once

#include <vtr/mdns/responder.hpp> // IWYU pragma: keep

namespace vtr::mdns {

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
auto responder<Socket, Timers, Observer, Frames, MaxServices>::who_holds(
    std::span<const std::byte> msg) noexcept -> holding {
  dns::reader r(msg);
  const auto h = r.read_header();
  if (!h || h->opcode() != 0 || (h->flags & 0xf) != 0) // 18.3, 18.11: ignored
    return {};
  for (unsigned i = 0; i < h->qdcount; ++i) {
    dns::reader::question q;
    if (!r.read_question(q))
      return {};
  }
  // Of a query the authority section alone: a probe's own records. Its answers are what the
  // asker knows, from whomever.
  const unsigned skipped = h->is_response() ? 0u : h->ancount;
  const unsigned until =
      h->is_response() ? unsigned{h->ancount} + h->nscount + h->arcount : skipped + h->nscount;
  mask found = 0;
  bool foreign = false; // an address of this computer that is not among our records
  holding held;
  for (unsigned i = 0; i < until; ++i) {
    dns::reader::record rr;
    if (!r.read_record(rr))
      break;
    const bool four = rr.type == dns::type_a && rr.rdata.size() == 4;
    const bool six = dual_stack && rr.type == dns::type_aaaa && rr.rdata.size() == 16;
    if (i < skipped || !(four || six) || (rr.rclass & 0x7fff) != dns::class_in ||
        !equal(rr.rname, name_))
      continue;
    if (rr.ttl == 0) {
      if (held.who == holder::nobody)
        held.who = holder::leaves;
      continue;
    }
    held.ttl = held.ttl == 0 ? rr.ttl : std::min(held.ttl, rr.ttl);
    held.who = holder::same; // until all records are seen
    if (const std::optional<mask> mine = ours(rr); mine.value_or(mask{0}) != 0)
      found |= *mine;
    else if (observer_.is_own(address_in_record(rr)))
      foreign = true;
    else
      return {holder::stranger, rr.ttl};
  }
  if (held.who == holder::same && (foreign || found != records_of(address_)))
    held.who = holder::differs;
  return held;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
bool responder<Socket, Timers, Observer, Frames, MaxServices>::own_message(
    std::span<const std::byte> msg, const endpoint& from, time::instant& next) noexcept {
  const echo whose = observer_.echo_of(msg, from);
  // What we sent on another link and hear on this one: the two are one cable, and with the
  // cache-flush bit its addresses put ours out of the caches in a second (14). They are
  // announced again, but not when they were sent within the last second, which protects them;
  // otherwise the two links would answer each other for ever.
  if (whose == echo::other_link && is_response(msg) &&
      (state_ == state::serving || state_ == state::announcing) &&
      timers_->now() - last_multicast_ >= time::seconds(1)) {
    announcements_owed_ = std::max<std::uint8_t>(announcements_owed_, 1);
    next = std::min(next, timers_->now());
  }
  // The other program may know a new address before we do. Then nothing is judged: run() reads
  // the addresses next, and starts anew with them.
  if (whose == echo::no && from_here(from) && state_ != state::waiting_address &&
      read_addresses() == address_)
    judge_other(msg, next);
  return whose != echo::no;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
void responder<Socket, Timers, Observer, Frames, MaxServices>::judge_other(
    std::span<const std::byte> msg, time::instant& next) noexcept {
  const holding held = who_holds(msg);
  switch (held.who) {
  case holder::nobody:
  case holder::stranger: // another machine's address: a conflict as any other
    break;
  case holder::same: // two that say the same are no conflict (9): each answers (6.6)
    // But the computer's own name is the other's, so that no address that only one of us knows yet
    // makes a conflict later. Two that probe at once both go on, or nobody would have it.
    if (is_computers() && (guest() || (!is_response(msg) && state_ != state::probing))) {
      become_guest(is_response(msg) ? held.ttl : 0);
    } else if (guest()) {
      leave_guest();
      ++stats_.reprobes;
      next = probe_after({});
    }
    break;
  case holder::leaves:
    if (guest() && is_computers()) { // the system's responder may be starting anew
      begin_host();
      observer_.state_changed(state_, label_);
    } else if (guest()) { // believed after a second, as every goodbye (10.1)
      guest_.asks = last_ask();
      guest_.due = timers_->now() + time::seconds(1);
    }
    break;
  case holder::differs:
    // An answer may hold a part of the other's records. What defends a name against a probe
    // holds them all, and so does a probe (8.2).
    if (guest() || !is_response(msg) || state_ == state::probing)
      become_guest(is_response(msg) ? held.ttl : 0);
    break;
  }
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
bool responder<Socket, Timers, Observer, Frames, MaxServices>::guest_asks(
    time::instant now, time::instant& next) noexcept {
  if (!guest() || now < guest_.due)
    return false;
  if (guest_.asks < last_ask())
    return true;
  leave_guest(); // nobody answers for the name any more
  next = probe_after({});
  return false;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
void responder<Socket, Timers, Observer, Frames, MaxServices>::become_guest(
    std::uint32_t ttl) noexcept {
  if (!guest_.active) {
    guest_.active = true;
    // Not ours to take back, nor to say of a type that the name has none of it.
    announced_set_ = {};
    deferred_.p.nsec = false;
  }
  // A lifetime of a few seconds would have us ask without end; one of days, trust for days.
  guest_.ttl = ttl == 0 ? 0 : std::clamp<std::uint32_t>(ttl, 10, 3600);
  guest_.since = timers_->now();
  guest_.asks = 0;
  plan_ask();
  if (ttl != 0 && std::exchange(guest_.unanswered, false))
    observer_.state_changed(state_, label_);
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
void responder<Socket, Timers, Observer, Frames, MaxServices>::begin_host() noexcept {
  leave_guest();
  if constexpr (shares_computer) {
    if (address_.empty() || !is_computers())
      return;
    become_guest(0);
    guest_.unanswered = true;
    // One question more than who hears another one probe: at once, not in step with others (5.2).
    guest_.asks = -1;
    guest_.since += time::milliseconds(static_cast<std::int64_t>(rng_.between(20, 120)));
    guest_.due = guest_.since;
  }
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
void responder<Socket, Timers, Observer, Frames, MaxServices>::plan_ask() noexcept {
  const std::int64_t ttl = guest_.ttl;
  std::int64_t wait_ms = 0;
  if (ttl == 0) // it probes, or probed when we yielded: a second, then twice as long (5.2)
    wait_ms = guest_.asks == 0 ? 1000 : guest_.asks == 1 ? 3000 : 7000;
  else if (guest_.asks == last_ask())
    wait_ms = 1000 * ttl;
  else // at 80, 85, 90 and 95 % of the records' lifetime, and up to 2 % later (5.2)
    wait_ms = ttl * (800 + 50 * std::int64_t{guest_.asks}) +
              static_cast<std::int64_t>(rng_.between(0, static_cast<std::uint64_t>(20 * ttl)));
  guest_.due = guest_.since + time::milliseconds(wait_ms);
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
vtr::task<void>
responder<Socket, Timers, Observer, Frames, MaxServices>::ask_holder(std::allocator_arg_t,
                                                                     step_frames&) {
  ++guest_.asks;
  plan_ask();
  auto fill = [&](message_writer& w) {
    w.write_header({0, 0, 1, 0, 0, 0});
    w.write_question(name_, dns::type_any, dns::class_in);
  };
  // One that does not go out counts too: the next one is asked, or the name is probed for.
  (void)co_await emit_groups(families_of(address_), fill);
}

} // namespace vtr::mdns
