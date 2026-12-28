// The bodies of mdns::browse_table's member functions (vtr/mdns/browse.hpp, which declares them
// with their contracts and includes this at its end) that decide what is asked, and when.
//
// A bare section number in this file, such as "(7.1)", is RFC 6762's.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/mdns/browse.hpp> // IWYU pragma: keep

namespace vtr::mdns {

// ---------------------------------------------------------------- when

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::put(subject& what, time::instant next, time::instant soon,
                                     time::instant now) noexcept {
  time::instant order = time::instant::max();
  if (const time::instant missing = what.missing_due(); missing > now) {
    next = std::min(next, missing);
  } else if (!what.asks_first(now)) {
    order = {subject::repeated + missing.ns};
  } else {
    if (what.turn == 0) // behind what its sender has waiting
      what.turn = what.from->turn = std::max(what.from->turn, turn_) + 1;
    order = {subject::first_ones + what.turn};
  }
  if (soon > now)
    next = std::min(next, soon);
  else
    order = soon;
  stand(times_, static_cast<detail::by_time&>(what), next);
  stand(asks_, static_cast<detail::by_order&>(what), order);
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::lack(subject& what, bool first, bool second,
                                      time::instant now) noexcept {
  if (first == what.parts[0].lacked() && second == what.parts[1].lacked())
    return;
  const time::instant ask = now + between_ms(20, 120); // (5.2)
  what.lack(0, first, ask);
  what.lack(1, second, ask);
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::look_whole(service& s, bool changed, time::instant now) noexcept {
  const bool whole = s.whole(now);
  if (whole != s.was_whole || (whole && changed))
    report(s);
  if (!whole && s.was_whole)
    s.lacking_since = now;
  s.was_whole = whole;
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::tell_services(host& h, time::instant now) noexcept {
  for (service& s : h.services)
    look_whole(s, true, now);
}

template <alloc::allocator Memory, class Note>
bool browse_table<Memory, Note>::arrange(service& s, time::instant now) noexcept {
  const time::instant never = time::instant::max();
  const bool there = s.ptr.alive(now);
  if (!there) {
    end(s);
    if (!s.told) {
      drop_ended(&s, now);
      return false;
    }
  }
  const bool offered = there && s.srv.alive(now) && s.port != 0;
  if (offered != s.wants_host) {
    s.wants_host = offered;
    s.at->wanted += offered ? 1u : std::uint32_t(-1);
    if (s.at->wanted == (offered ? 1u : 0u)) // the others change nothing for it
      arrange(*s.at, now);
  }
  const bool may_lack = there && !s.keeps_name();
  lack(s, may_lack && !s.srv.alive(now), may_lack && lacks_text(s, now), now);
  if (there && s.ptr.ask_at <= now) { // that is a question for its type
    time::instant& again = types_[s.type].again_at;
    again = std::min(again, std::exchange(s.ptr.ask_at, never));
  }
  time::instant next = never, soon = never;
  if (there) {
    next = std::min(s.ptr.until, s.ptr.ask_at);
    if (s.text_by > now)
      next = std::min(next, s.text_by);
    for (const record_life* life : {&s.srv, &s.said})
      if (life->alive(now)) {
        next = std::min(next, life->until);
        soon = std::min(soon, life->ask_at);
      }
  }
  put(s, next, soon, now);
  look_whole(s, false, now);
  return true;
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::arrange(host& h, time::instant now) noexcept {
  const time::instant never = time::instant::max();
  bool ended = false, near_alone = true;
  time::instant next = never;
  h.last = nullptr;
  for (host_address** at = &h.addresses; *at != nullptr;) {
    host_address* const a = *at;
    if (!a->life.alive(now)) {
      *at = a->next;
      h.by_address.erase(*a);
      --h.count;
      give_back(a);
      ended = true;
      continue;
    }
    next = std::min(next, a->life.until);
    near_alone = near_alone && detail::of_link_alone(a->address);
    h.last = a;
    at = &a->next;
  }
  if (ended)
    for (const std::size_t kind : {0, 1})
      plan_host(h, kind, now);
  // One that has only addresses that it gave itself may have others: it is asked for them twice.
  const bool lacks =
      h.wanted != 0 && (h.addresses == nullptr || h.refused || (near_alone && h.rest_asked < 2));
  lack(h, lacks, lacks && ipv6_, now);
  put(h, next, h.wanted == 0 ? never : std::min(h.ask_at[0], h.ask_at[1]), now);
  if (ended)
    tell_services(h, now);
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::plan_host(host& h, std::size_t kind, time::instant now) noexcept {
  // One question brings all addresses of a kind: it is planned for the one that ends first.
  host_address* first = nullptr;
  bool doubted = false;
  for (host_address* a = h.addresses; a != nullptr; a = a->next) {
    if (a->address.is_v4_mapped() != (kind == 0) || !a->life.alive(now) || a->life.leaving)
      continue;
    if (a->life.doubted)
      doubted = true;
    else if (first == nullptr || a->life.until < first->life.until)
      first = a;
  }
  if (!doubted) // else doubt() has planned one, which stays
    h.ask_at[kind] = time::instant::max();
  if (first == nullptr)
    return;
  plan(first->life, now);
  h.ask_at[kind] = std::min(h.ask_at[kind], first->life.ask_at);
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::catch_up(time::instant now) noexcept {
  while (time::timer_node* const n = times_.pop_expired(now)) {
    subject& what = static_cast<subject&>(static_cast<detail::by_time&>(*n));
    if (what.is_host)
      arrange(static_cast<host&>(what), now);
    else
      (void)arrange(static_cast<service&>(what), now);
  }
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::type_asked(std::size_t type, time::instant now,
                                            time::instant by) noexcept {
  type_state& t = types_[type];
  if (t.ask_at <= by) {
    t.ask_at = now + t.wait;
    t.wait = std::min(t.wait * 2, time::seconds(3600)); // (5.2)
  }
  t.again_at = time::instant::max();
  t.asked = now;
  for (service* s = first_; s != nullptr; s = s->after) {
    if (s->type != type || !s->ptr.alive(now) || s->ptr.doubted)
      continue;
    const time::instant planned = s->ptr.ask_at;
    if (planned != time::instant::max() && s->ptr.question_time() > by)
      continue;
    plan(s->ptr, by);
    if (s->ptr.ask_at != planned)
      (void)arrange(*s, now);
  }
}

template <alloc::allocator Memory, class Note>
time::instant browse_table<Memory, Note>::next_question(time::instant now) const noexcept {
  if (known_next_ != nullptr)
    return now;
  time::instant due = times_.next();
  for (const type_state& t : types_)
    if (t.size != 0)
      due = std::min(due, t.due());
  if (!asks_.empty())
    due = std::min(due, asks_.next().ns < subject::first_ones ? now : missing_allowed());
  return std::max(due, now);
}

// ---------------------------------------------------------------- what

template <alloc::allocator Memory, class Note>
bool browse_table<Memory, Note>::known_answer(const service& s, time::instant now) noexcept {
  // Of less than a second the TTL would be 0, a goodbye.
  return s.ptr.alive(now) && !s.ptr.doubted &&
         (s.ptr.until - now) * 2 >= time::seconds(s.ptr.ttl) &&
         s.ptr.until - now >= time::seconds(1);
}

template <alloc::allocator Memory, class Note>
std::uint16_t browse_table<Memory, Note>::write_known(dns::writer& w, std::size_t room,
                                                      time::instant now) noexcept {
  std::uint16_t written = 0;
  for (; known_next_ != nullptr; known_next_ = known_next_->after) {
    const service& s = *known_next_;
    if ((known_types_ >> s.type & 1) == 0 || !known_answer(s, now))
      continue;
    const dns::name instance = name_of(s), type = name_of(types_[s.type]);
    if (w.size() + type.size + 10 + instance.size > room)
      return written;
    w.write_record(type, dns::type_ptr, dns::class_in,
                   static_cast<std::uint32_t>((s.ptr.until - now).ns / 1'000'000'000),
                   std::as_bytes(std::span(instance.bytes, instance.size)));
    ++written;
  }
  return written;
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::ask_about(service& s, detail::questions& out, bool missing,
                                           time::instant now) noexcept {
  const dns::name name = name_of(s);
  for (record_life* life : {&s.srv, &s.said})
    if (life->alive(now) && life->ask_at <= now &&
        out.ask(name, life == &s.srv ? dns::type_srv : dns::type_txt))
      plan(*life, now);
  if (!missing)
    return;
  if (s.parts[0].due() <= now && out.ask(name, dns::type_srv))
    s.parts[0].asked(now);
  if (s.parts[1].due() <= now && out.ask(name, dns::type_txt)) {
    s.parts[1].asked(now);
    // Who does not answer the second question either has none (RFC 6763 6.1), and is not asked
    // for it all day.
    const bool waited_for = s.text_by == time::instant::max();
    if ((waited_for || s.text_denied) && ++s.text_asked == 2) {
      s.text_denied = false;
      if (waited_for)
        s.text_by = now + time::milliseconds(250); // twice the time that an answer may take (6)
    }
  }
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::ask_about(host& h, detail::questions& out, bool missing,
                                           time::instant now) noexcept {
  bool asked = false;
  for (const std::size_t kind : {0, 1}) {
    const bool soon = h.ask_at[kind] <= now, lacked = missing && h.parts[kind].due() <= now;
    if ((!soon && !lacked) || (kind == 1 && !ipv6_) ||
        !out.ask(h.name, kind == 0 ? dns::type_a : dns::type_aaaa))
      continue;
    if (lacked) {
      h.parts[kind].asked(now);
      asked = true;
    }
    if (soon) {
      h.ask_at[kind] = time::instant::max();
      plan_host(h, kind, now);
    }
  }
  if (asked && h.addresses != nullptr)
    ++h.rest_asked;
}

template <alloc::allocator Memory, class Note>
std::size_t browse_table<Memory, Note>::write_question(std::span<std::byte> out,
                                                       time::instant now) noexcept {
  catch_up(now);
  dns::writer w(out);
  dns::header head;
  w.bytes(std::array<std::byte, 12>{}); // the room of the header, whose counts are known at the end
  if (known_next_ != nullptr)
    head.ancount = write_known(w, out.size(), now);
  if (head.ancount == 0) { // the known answers have gone, or ended meanwhile
    detail::questions asked{.into = w, .room = out.size()};
    known_types_ = 0;
    for (std::size_t i = 0; i < types_.size(); ++i)
      if (types_[i].size != 0 && types_[i].due() <= now &&
          asked.ask(name_of(types_[i]), dns::type_ptr)) {
        type_asked(i, now, now);
        known_types_ |= static_cast<std::uint8_t>(1u << i);
      }
    while (!asked.full && !asks_.empty()) {
      time::timer_node* const first = asks_.first();
      subject& what = static_cast<subject&>(static_cast<detail::by_order&>(*first));
      host* const h = what.is_host ? static_cast<host*>(&what) : nullptr;
      service* const s = what.is_host ? nullptr : static_cast<service*>(&what);
      if (h != nullptr)
        arrange(*h, now); // whoever wanted it may have gone
      else if (!arrange(*s, now))
        continue;
      if (asks_.first() != first)
        continue;
      const bool allowed = missing_allowed() <= now;
      if (first->when.ns >= subject::first_ones && !allowed)
        break;
      const std::size_t name =
          h != nullptr ? h->name.size : 1u + s->label[0] + types_[s->type].size;
      if (asked.count != 0 && w.size() + 2 * (name + 4) > out.size())
        break; // both of its questions go together
      const bool missing = allowed && what.missing_due() <= now;
      if (missing) {
        missing_paid_ = std::max(missing_paid_, now) + question_gap;
        turn_ = std::max(turn_, what.turn);
      }
      if (h != nullptr)
        ask_about(*h, asked, missing, now);
      else
        ask_about(*s, asked, missing, now);
      if (h != nullptr)
        arrange(*h, now);
      else
        (void)arrange(*s, now);
    }
    if (asked.count == 0)
      return 0;
    head.qdcount = asked.count;
    if (known_types_ != 0) {
      known_next_ = first_;
      head.ancount = write_known(w, out.size(), now);
    }
  }
  if (known_next_ != nullptr)
    head.flags |= detail::truncated_flag;
  dns::writer(out).write_header(head);
  ++stats_.questions;
  return w.ok() ? w.size() : 0;
}

} // namespace vtr::mdns
