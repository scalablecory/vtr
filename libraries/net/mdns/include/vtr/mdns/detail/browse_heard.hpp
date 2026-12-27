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
// The name that `rdata` (in `message`) holds from its byte `at` on; false unless it is one
// that ends with the data.
inline bool name_in_data(std::span<const std::byte> message, std::span<const std::byte> rdata,
                         std::size_t at, dns::name& out) noexcept {
  if (rdata.size() <= at)
    return false;
  const auto start = static_cast<std::size_t>(rdata.data() - message.data());
  dns::reader r(message);
  r.seek(start + at);
  return r.read_name(out) && r.offset() == start + rdata.size();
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
  if (h->is_response())
    heard_response(r, *h, message, from, now, kept);
  else
    heard_query(r, *h, message, now);
}

template <alloc::allocator Memory, class Note>
template <class Kept>
void browse_table<Memory, Note>::heard_response(dns::reader r, const dns::header& h,
                                                std::span<const std::byte> message,
                                                const io::ipv6_address& from, time::instant now,
                                                Kept kept) noexcept {
  ++messages_;
  for (unsigned i = 0; i < h.qdcount; ++i) {
    dns::reader::question q;
    if (!r.read_question(q)) {
      ++stats_.malformed;
      return;
    }
  }
  const unsigned records = unsigned{h.ancount} + h.nscount + h.arcount;
  // The records of one message come in any order: first the services, then their hosts, then
  // the hosts' addresses, and when all of these are known, what they replace.
  enum : std::uint8_t { pointers, services, addresses, replaced, passes };
  for (unsigned pass = pointers; pass < passes; ++pass) {
    dns::reader at = r;
    for (unsigned i = 0; i < records; ++i) {
      dns::reader::record rr;
      if (!at.read_record(rr)) {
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
    }
  }
}

template <alloc::allocator Memory, class Note>
template <class Kept>
void browse_table<Memory, Note>::on_pointer(std::span<const std::byte> message,
                                            const dns::reader::record& rr,
                                            const io::ipv6_address& from, time::instant now,
                                            Kept kept) noexcept {
  dns::name instance;
  const std::size_t type = type_of({rr.rname.bytes, rr.rname.size});
  if (type == types_.size() || !detail::name_in_data(message, rr.rdata, 0, instance) ||
      type_of_instance(instance) != type)
    return;
  service* s = find(instance);
  if (s == nullptr) {
    if (detail::is_goodbye(rr.ttl))
      return;
    s = new_service(instance, type, from, kept(std::span(instance.bytes + 1, instance.bytes[0])),
                    now);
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
  if (type_of_instance(rr.rname) == types_.size())
    return;
  service* const s = find(rr.rname);
  dns::name target; // the root as the host means "not here" (RFC 2782)
  if (s == nullptr || !detail::name_in_data(message, rr.rdata, 6, target) || target.size <= 1)
    return;
  // Port 0: it keeps the name for a service that it does not offer, or not any more (RFC 6763 8).
  // Then nothing about it is asked for: when it offers one, it says so.
  const std::uint16_t offered_at = load_be16(rr.rdata.data() + 4);
  const bool same =
      s->srv.ttl != 0 && offered_at == s->port && (offered_at == 0 || equal(s->at->name, target));
  if (!same) {
    // Another host or port replaces what is known only with the cache-flush bit, and only what
    // is older than a second (10.2), or was said by the same neighbor: it has one place.
    const bool replaces = (rr.rclass & detail::flush_bit) != 0 &&
                          (now - s->srv.heard > time::seconds(1) || s->from->address == from);
    if (detail::is_goodbye(rr.ttl) || (s->srv.alive(now) && !s->keeps_name() && !replaces))
      return;
    if (offered_at != 0 && !move_to(*s, target)) { // no memory
      s->srv.leaves(now); // what is known is wrong: then it is asked for again
      (void)arrange(*s, now);
      return;
    }
    s->port = offered_at;
  }
  s->srv.believe(rr.ttl, now);
  plan(s->srv, now);
  if (offered_at == 0)
    s->srv.ask_at = s->said.ask_at = time::instant::max();
  if (arrange(*s, now) && !same && s->whole(now))
    report(*s);
}

template <alloc::allocator Memory, class Note>
bool browse_table<Memory, Note>::keep_text(service& of, std::span<const std::byte> text) noexcept {
  std::byte* data = nullptr;
  if (!text.empty()) {
    data = static_cast<std::byte*>(memory_.allocate(text.size(), 1));
    if (data == nullptr) {
      ++stats_.no_memory;
      return false;
    }
    std::memcpy(data, text.data(), text.size());
  }
  if (of.text_data != nullptr)
    memory_.deallocate(of.text_data, of.text_size, 1);
  of.text_data = data;
  of.text_size = static_cast<std::uint16_t>(text.size());
  of.text_by = {};
  of.text_new = true;
  return true;
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::on_text(const dns::reader::record& rr,
                                         const io::ipv6_address& from, time::instant now) noexcept {
  if (type_of_instance(rr.rname) == types_.size())
    return;
  service* const s = find(rr.rname);
  if (s == nullptr)
    return;
  const bool same =
      s->said.ttl != 0 && std::ranges::equal(rr.rdata, std::span(s->text_data, s->text_size));
  if (!same) {
    const bool replaces = (rr.rclass & detail::flush_bit) != 0 && // as another host above
                          (now - s->said.heard > time::seconds(1) || s->from->address == from);
    if (detail::is_goodbye(rr.ttl) || (s->said.alive(now) && !replaces))
      return;
    if (!keep_text(*s, rr.rdata)) {
      s->said.leaves(now); // as the place above
      (void)arrange(*s, now);
      return;
    }
  }
  s->said.believe(rr.ttl, now);
  plan(s->said, now);
  if (arrange(*s, now) && !same && s->whole(now))
    report(*s);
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
void browse_table<Memory, Note>::heard_query(dns::reader r, const dns::header& h,
                                             std::span<const std::byte> message,
                                             time::instant now) noexcept {
  // The rest of a truncated query's known answers is in messages to come (7.2).
  unsigned ours = 0; // bit n: it asks for type n
  for (unsigned i = 0; i < h.qdcount; ++i) {
    dns::reader::question q;
    if (!r.read_question(q)) {
      ++stats_.malformed;
      return;
    }
    // One that asks for unicast answers (5.4) brings none to us.
    if (q.type == dns::type_ptr && q.qclass == dns::class_in)
      ours |= 1u << type_of({q.qname.bytes, q.qname.size});
  }
  ours &= (1u << types_.size()) - 1;
  if (ours == 0 || (h.flags & detail::truncated_flag) != 0)
    return;
  // An answer that it knows and we do not would be kept from us (7.3).
  for (unsigned i = 0; i < h.ancount; ++i) {
    dns::reader::record rr;
    if (!r.read_record(rr)) {
      ++stats_.malformed;
      return;
    }
    const std::size_t type = type_of({rr.rname.bytes, rr.rname.size});
    if (rr.type != dns::type_ptr || type == types_.size())
      continue;
    dns::name instance;
    const service* const s =
        detail::name_in_data(message, rr.rdata, 0, instance) && type_of_instance(instance) == type
            ? find(instance)
            : nullptr;
    if (s == nullptr || !known_answer(*s, now))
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
