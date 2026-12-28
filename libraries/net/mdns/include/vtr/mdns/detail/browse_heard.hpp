// The bodies of mdns::browse_table's member functions (vtr/mdns/browse.hpp, which declares them
// with their contracts and includes this at its end) that read the messages of others.
//
// A bare section number in this file, such as "(7.1)", is RFC 6762's.
#pragma once

#include <algorithm>
#include <cstring>
#include <new>
#include <vtr/core/endian.hpp>
#include <vtr/mdns/answer.hpp>
#include <vtr/mdns/browse.hpp> // IWYU pragma: keep

namespace vtr::mdns {

namespace detail {
// The name that `rdata` (in `message`) holds from its byte `at` on; of size 0 unless it is one
// that ends with the data.
[[gnu::noinline]] inline dns::name name_in_data(std::span<const std::byte> message,
                                                std::span<const std::byte> rdata,
                                                std::size_t at) noexcept {
  dns::name out;
  const auto start = static_cast<std::size_t>(rdata.data() - message.data());
  dns::reader r(message);
  r.seek(start + at);
  if (rdata.size() <= at || !r.read_name(out) || r.offset() != start + rdata.size())
    out.size = 0;
  return out;
}
// A function of its own, for its two callers.
[[gnu::noinline]] inline bool next_record(dns::reader& r, dns::reader::record& out) noexcept {
  return r.read_record(out);
}
} // namespace detail

template <alloc::allocator Memory, class Note>
template <class Kept>
void browse_table<Memory, Note>::heard(std::span<const std::byte> message,
                                       const io::ipv6_address& from, time::instant now,
                                       Kept kept) noexcept {
  dns::reader r(message);
  const auto h = r.read_header();
  if (!h) {
    ++stats_.malformed;
    return;
  }
  if (h->opcode() != 0 || (h->flags & 0xf) != 0) // silently ignored (18.3, 18.11)
    return;
  catch_up(now);
  unsigned ours = 0; // bit n: it asks for type n
  for (unsigned i = 0; i < h->qdcount; ++i) {
    dns::reader::question q;
    if (!r.read_question(q)) {
      ++stats_.malformed;
      return;
    }
    // One that asks for unicast answers (5.4) brings none to us.
    if (!h->is_response() && q.type == dns::type_ptr && q.qclass == dns::class_in)
      ours |= 1u << type_of(detail::bytes_of(q.qname));
  }
  ours &= (1u << types_.size()) - 1;
  if (h->is_response())
    heard_response(r, *h, message, from, now, kept);
  // The rest of a truncated query's known answers is in messages to come (7.2).
  else if (ours != 0 && (h->flags & detail::truncated_flag) == 0)
    heard_query(r, *h, ours, message, now);
}

template <alloc::allocator Memory, class Note>
template <class Kept>
void browse_table<Memory, Note>::heard_response(dns::reader r, const dns::header& h,
                                                std::span<const std::byte> message,
                                                const io::ipv6_address& from, time::instant now,
                                                Kept kept) noexcept {
  ++messages_;
  const unsigned records = unsigned{h.ancount} + h.nscount + h.arcount;
  // The records of one message come in any order: first the services, then their hosts, then
  // the hosts' addresses, and when all of these are known, what they replace.
  enum : std::uint8_t { pointers, services, addresses, replaced, passes };
  dns::reader::record rr;
  for (unsigned pass = pointers; pass < passes; ++pass) {
    dns::reader at = r;
    for (unsigned i = 0; i < records; ++i) {
      if (!detail::next_record(at, rr)) {
        if (pass == pointers)
          ++stats_.malformed;
        break; // what came before it counts
      }
      if ((rr.rclass & 0x7fff) != dns::class_in)
        continue;
      const bool address = rr.type == dns::type_a || (rr.type == dns::type_aaaa && ipv6_);
      if (pass == pointers && rr.type == dns::type_ptr)
        on_pointer(message, rr, from, now, kept);
      else if (pass == services && rr.type == dns::type_srv)
        on_service(message, rr, from, now);
      else if (pass == services && rr.type == dns::type_txt && texts_)
        on_text(rr, from, now);
      else if (pass == addresses && address)
        on_address(rr, now);
      else if (pass == replaced && address)
        after_addresses(rr, now);
      else if (pass == replaced && rr.type == dns::type_nsec)
        on_types_there(message, rr, now);
    }
  }
}

template <alloc::allocator Memory, class Note>
template <class Kept>
void browse_table<Memory, Note>::on_pointer(std::span<const std::byte> message,
                                            const dns::reader::record& rr,
                                            const io::ipv6_address& from, time::instant now,
                                            Kept kept) noexcept {
  const std::size_t type = type_of(detail::bytes_of(rr.rname));
  if (type == types_.size())
    return;
  const dns::name instance = detail::name_in_data(message, rr.rdata, 0);
  if (type_of_instance(instance) != type)
    return;
  const std::span<const std::uint8_t> label(instance.bytes + 1, instance.bytes[0]);
  service* s = find(label, type);
  if (s == nullptr) {
    if (detail::is_goodbye(rr.ttl))
      return;
    s = new_service(label, type, from, kept(label), now);
    if (s == nullptr)
      return;
  } else if (!s->srv.alive(now) && !detail::is_goodbye(rr.ttl)) {
    // Whoever had it fell silent. While that one is there, nobody takes it over by saying so.
    offered_by(*s, from);
  }
  s->ptr.believe(rr.ttl, now);
  if (s->ended && s->ptr.alive(now)) { // it is back before its end was told
    s->ended = false;
    s->from->services += s->kept ? 0 : 1;
  }
  plan(s->ptr, now);
  (void)arrange(*s, now);
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::on_service(std::span<const std::byte> message,
                                            const dns::reader::record& rr,
                                            const io::ipv6_address& from,
                                            time::instant now) noexcept {
  service* const s = find(rr.rname);
  if (s == nullptr)
    return;
  const dns::name target = detail::name_in_data(message, rr.rdata, 6);
  if (target.size <= 1) // the root as the host means "not here" (RFC 2782)
    return;
  // Port 0: it keeps the name for a service that it does not offer, or not any more (RFC 6763 8).
  // Then nothing about it is asked for: when it offers one, it says so.
  const std::uint16_t offered_at = load_be16(rr.rdata.data() + 4);
  const bool same =
      s->srv.ttl != 0 && offered_at == s->port &&
      (offered_at == 0 || same_name(detail::bytes_of(s->at->name), detail::bytes_of(target)));
  if (!same) {
    if (!may_replace(*s, s->srv, s->keeps_name(), rr, from, now))
      return;
    if (offered_at != 0 && !move_to(*s, target)) { // no memory
      s->srv.leaves(now); // what is known is wrong: then it is asked for again
      (void)arrange(*s, now);
      return;
    }
    s->port = offered_at;
  }
  if (!detail::is_goodbye(rr.ttl))
    s->parts[0].none_until = {};
  heard_again(*s, s->srv, rr.ttl, !same, now);
}

template <alloc::allocator Memory, class Note>
bool browse_table<Memory, Note>::may_replace(const service& s, const record_life& old, bool nothing,
                                             const dns::reader::record& rr,
                                             const io::ipv6_address& from,
                                             time::instant now) noexcept {
  if (detail::is_goodbye(rr.ttl))
    return false;
  return nothing || !old.alive(now) ||
         ((rr.rclass & detail::flush_bit) != 0 &&
          (now - old.heard > time::seconds(1) || s.from->address == from));
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::heard_again(service& s, record_life& life, std::uint32_t ttl,
                                             bool changed, time::instant now) noexcept {
  life.believe(ttl, now);
  plan(life, now);
  if (&life == &s.srv && s.port == 0)
    s.srv.ask_at = s.said.ask_at = time::instant::max();
  if (arrange(s, now) && changed && s.whole(now))
    report(s);
}

template <alloc::allocator Memory, class Note>
bool browse_table<Memory, Note>::keep_text(service& of, std::span<const std::byte> text) noexcept {
  std::byte* data = nullptr;
  if (!text.empty()) {
    data = static_cast<std::byte*>(detail::take_block(memory_, text.size(), 1));
    if (data == nullptr) {
      ++stats_.no_memory;
      return false;
    }
    std::memcpy(data, text.data(), text.size());
  }
  // One without a text says so in either of two ways: from one to the other nothing changes.
  if (!detail::says_nothing(text) || !detail::says_nothing({of.text_data, of.text_size}))
    of.text_new = true;
  if (of.text_data != nullptr)
    detail::give_block(memory_, of.text_data, of.text_size, 1);
  of.text_data = data;
  of.text_size = static_cast<std::uint16_t>(text.size());
  of.text_by = {};
  of.text_denied = false;
  return true;
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::on_text(const dns::reader::record& rr,
                                         const io::ipv6_address& from, time::instant now) noexcept {
  service* const s = find(rr.rname);
  if (s == nullptr)
    return;
  const bool same =
      s->said.ttl != 0 && std::ranges::equal(rr.rdata, std::span(s->text_data, s->text_size));
  if (!same) {
    if (!may_replace(*s, s->said, false, rr, from, now))
      return;
    if (!keep_text(*s, rr.rdata)) {
      s->said.leaves(now); // as the place above
      (void)arrange(*s, now);
      return;
    }
  }
  if (!detail::is_goodbye(rr.ttl))
    s->parts[1].none_until = {};
  heard_again(*s, s->said, rr.ttl, !same && s->text_new, now);
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::on_address(const dns::reader::record& rr,
                                            time::instant now) noexcept {
  io::ipv6_address address;
  if (rr.type == dns::type_a) {
    if (rr.rdata.size() != 4)
      return;
    const io::ipv4_address four{load_be32(rr.rdata.data())};
    if (!detail::reachable_address(four))
      return;
    address = io::ipv6_address::mapped(four);
  } else {
    if (rr.rdata.size() != address.bytes.size())
      return;
    std::memcpy(address.bytes.data(), rr.rdata.data(), address.bytes.size());
    if (!detail::reachable_address(address))
      return;
  }
  host* const h = find_host(rr.rname);
  if (h == nullptr)
    return;
  const std::uint64_t hash = detail::hash_of(names_key_, address);
  host_address* a =
      h->by_address.find(hash, [&](const host_address& one) { return one.address == address; });
  if (a == nullptr) {
    if (detail::is_goodbye(rr.ttl) || (most_ != no_limit && h->count >= most_addresses))
      return;
    a = make<host_address>();
    if (a == nullptr) {
      h->refused_in = messages_;
      return;
    }
    a->address = address;
    a->hash = hash;
    h->by_address.insert(*a);
    (h->last == nullptr ? h->addresses : h->last->next) = a;
    h->last = a;
    ++h->count;
    h->changed = true;
  }
  if (!detail::is_goodbye(rr.ttl))
    h->parts[address.is_v4_mapped() ? 0 : 1].none_until = {};
  record_life& life = a->life;
  const bool left = life.leaving;
  life.believe(rr.ttl, now);
  h->changed = h->changed || life.leaving != left;
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::after_addresses(const dns::reader::record& rr,
                                                 time::instant now) noexcept {
  host* const h = find_host(rr.rname);
  if (h == nullptr)
    return;
  const bool four = rr.type == dns::type_a;
  const bool flushes = (rr.rclass & detail::flush_bit) != 0 && !detail::is_goodbye(rr.ttl);
  // Once in a message for all its records of one kind.
  if (h->done_for != messages_) {
    h->done_for = messages_;
    h->done = 0;
  }
  const auto kind = static_cast<std::uint8_t>(1u << ((four ? 0 : 2) + (flushes ? 1 : 0)));
  if ((h->done & kind) != 0)
    return;
  h->done |= kind;
  h->refused = h->refused_in == messages_; // then its addresses are asked for again
  // With the cache-flush bit, these are all that the host has: what is older than a second ends
  // in one (10.2).
  if (flushes)
    for (host_address* a = h->addresses; a != nullptr; a = a->next)
      if (a->address.is_v4_mapped() == four && !a->life.leaving &&
          now - a->life.heard > time::seconds(1)) {
        a->life.leaves(now);
        h->changed = true;
      }
  plan_host(*h, four ? 0 : 1, now);
  arrange(*h, now);
  if (std::exchange(h->changed, false))
    tell_services(*h, now);
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::on_types_there(std::span<const std::byte> message,
                                                const dns::reader::record& rr,
                                                time::instant now) noexcept {
  const auto there = detail::types_there::read(message, rr.rdata);
  if (!there)
    return;
  const bool goodbye = detail::is_goodbye(rr.ttl);
  // Whether a part is believed not to be there; `known`: there is one, whatever this says, also in
  // the second after its goodbye. Else a stranger's goodbye and denial would hide it for longer.
  const auto believe_none = [&](detail::missing_part& part, std::uint16_t type, bool known) {
    const bool none = !goodbye && !there->has(type) && !known;
    if (none)
      part.none_until = now + time::seconds(std::min(rr.ttl, detail::longest_none));
    else
      part.may_be_there(now);
    return none;
  };
  if (host* const h = find_host(rr.rname)) {
    believe_none(h->parts[0], dns::type_a, h->has_kind(0, now));
    believe_none(h->parts[1], dns::type_aaaa, h->has_kind(1, now));
    arrange(*h, now);
  }
  service* const s = find(rr.rname);
  if (s == nullptr)
    return;
  believe_none(s->parts[0], dns::type_srv, s->srv.alive(now));
  bool another = false;
  if (believe_none(s->parts[1], dns::type_txt, s->said.alive(now)) && lacks_text(*s, now)) {
    another = !detail::says_nothing({s->text_data, s->text_size}); // the last one
    if (another)
      (void)keep_text(*s, {}); // that takes no memory
    s->said = {};
    s->text_by = {};
    s->text_denied = true;
    s->text_asked = 0;
  }
  if (arrange(*s, now))
    look_whole(*s, another, now);
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::heard_query(dns::reader r, const dns::header& h, unsigned ours,
                                             std::span<const std::byte> message,
                                             time::instant now) noexcept {
  dns::reader::record rr;
  // An answer that it knows and we do not would be kept from us (7.3).
  for (unsigned i = 0; i < h.ancount; ++i) {
    if (!detail::next_record(r, rr)) {
      ++stats_.malformed;
      return;
    }
    const std::size_t type = type_of(detail::bytes_of(rr.rname));
    if (rr.type != dns::type_ptr || type == types_.size())
      continue;
    const service* const s = find(detail::name_in_data(message, rr.rdata, 0));
    if (s == nullptr || s->type != type || !known_answer(*s, now))
      ours &= ~(1u << type);
  }
  // Ours is planned for this second: it counts as asked.
  const time::instant soon = now + time::seconds(1);
  for (std::size_t i = 0; i < types_.size(); ++i)
    if ((ours >> i & 1) != 0 && types_[i].due() <= soon) {
      ++stats_.suppressed;
      type_asked(i, now, soon);
    }
}

} // namespace vtr::mdns
