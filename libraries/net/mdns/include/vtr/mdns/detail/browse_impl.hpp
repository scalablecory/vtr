// The bodies of mdns::browse_table's member functions (vtr/mdns/browse.hpp, which declares
// them with their contracts and includes this at its end).
//
// A bare section number in this file, such as "(7.1)", is RFC 6762's.
#pragma once

#include <algorithm>
#include <cstring>
#include <new>
#include <vtr/core/endian.hpp>
#include <vtr/mdns/answer.hpp>
#include <vtr/mdns/browse.hpp> // IWYU pragma: keep
#include <vtr/mdns/shown_text.hpp>

namespace vtr::mdns {

namespace detail {
inline constexpr std::uint16_t flush_bit = 0x8000, unicast_bit = 0x8000;
inline constexpr std::uint16_t truncated_flag = 0x0200;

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

template <alloc::allocator Memory>
browse_table<Memory>::browse_table(const browse_config& c, time::instant now, Memory memory)
    : most_(c.most), ipv6_(c.ipv6), texts_(c.texts), ask_type_(now), rng_(c.seed), memory_(memory) {
  if (!c.valid()) {
    if (c.most != 0)
      vtr::raise<vtr::invalid_argument>(text_error::service_type);
    vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
  }
  char text[32]; // a valid type has 21 bytes at most
  const std::size_t n = std::strlen(c.type);
  std::memcpy(text, c.type, n);
  std::memcpy(text + n, ".local", 7);
  type_.assign(text);
  ask_type_ += between_ms(20, 120);
}

template <alloc::allocator Memory>
browse_table<Memory>::~browse_table() {
  while (first_ != nullptr)
    drop(first_);
}

template <alloc::allocator Memory>
void browse_table<Memory>::believe(record_life& life, std::uint32_t ttl,
                                   time::instant now) noexcept {
  if (ttl == 0 || ttl > 0x7fffffffu) { // a goodbye (10.1); the top bit means 0 (RFC 2181 8)
    life.until = std::min(life.until, now + time::seconds(1));
    life.ask_at = time::instant::max();
    return;
  }
  life.ttl = std::min(ttl, longest_ttl);
  life.heard = now;
  life.until = now + time::seconds(life.ttl);
  life.asked = 0;
  life.doubted = false;
  plan_refresh(life);
}

template <alloc::allocator Memory>
void browse_table<Memory>::doubt(time::instant now, time::duration rest) noexcept {
  // What the answers to the question for the type do not bring by themselves is asked for once,
  // after the time that they take; that question is for the pointer.
  const time::instant ask = now + time::seconds(1) + between_ms(20, 120);
  for (place* p = first_; p != nullptr; p = p->next)
    for (record_life* life : {&p->ptr, &p->srv, &p->addr, &p->addr6, &p->addr_local, &p->said}) {
      life->until = std::min(life->until, now + rest);
      life->asked = most_refreshes;
      life->ask_at = life == &p->ptr ? time::instant::max() : ask;
      life->doubted = true;
    }
}

template <alloc::allocator Memory>
void browse_table<Memory>::plan_refresh(record_life& life) noexcept {
  const unsigned times = life.ttl >= 60 ? most_refreshes : life.ttl >= 10 ? 1 : 0;
  if (life.asked >= times) {
    life.ask_at = time::instant::max();
    return;
  }
  // At 80, 85, 90 and 95 % of its time, and up to 2 % later (5.2).
  const std::int64_t percent = std::int64_t{life.ttl} * 10; // in milliseconds
  life.ask_at =
      life.heard + time::milliseconds(percent * (80 + 5 * life.asked)) + between_ms(0, percent * 2);
}

template <alloc::allocator Memory>
void browse_table<Memory>::look_at(place& p, time::instant now) noexcept {
  if ((p.whole(now) && !lacks_text(p, now)) || !p.ptr.alive(now)) {
    p.ask_missing = time::instant::max();
  } else if (p.ask_missing == time::instant::max()) {
    p.lacking_since = now;
    p.missing_wait = time::seconds(1);
    p.ask_missing = now + between_ms(20, 120);
  }
}

template <alloc::allocator Memory>
void browse_table<Memory>::sweep(time::instant now) noexcept {
  for (place* p = first_; p != nullptr;) {
    place* const next = p->next;
    if (!p->ptr.alive(now) && !p->told)
      drop(p);
    else
      look_at(*p, now);
    p = next;
  }
}

template <alloc::allocator Memory>
void browse_table<Memory>::drop(place* p) noexcept {
  place** at = &first_;
  while (*at != p)
    at = &(*at)->next;
  *at = p->next;
  --count_;
  if (p->text_data != nullptr)
    memory_.deallocate(p->text_data, p->text_size, 1);
  p->~place();
  memory_.deallocate(p, sizeof(place), alignof(place));
}

template <alloc::allocator Memory>
auto browse_table<Memory>::find(const dns::name& name) noexcept -> place* {
  for (place* p = first_; p != nullptr; p = p->next)
    if (p->label[0] == name.bytes[0] && equal(instance_name(*p), name))
      return p;
  return nullptr;
}

template <alloc::allocator Memory>
dns::name browse_table<Memory>::instance_name(const place& p) const noexcept {
  dns::name out;
  const std::size_t label = 1u + p.label[0];
  std::memcpy(out.bytes, p.label, label);
  std::memcpy(out.bytes + label, type_.bytes, type_.size);
  out.size = label + type_.size;
  return out;
}

template <alloc::allocator Memory>
bool browse_table<Memory>::is_instance(const dns::name& name) const noexcept {
  const std::size_t label = 1u + name.bytes[0];
  if (name.bytes[0] == 0 || name.size != label + type_.size)
    return false;
  dns::name rest;
  rest.size = type_.size;
  std::memcpy(rest.bytes, name.bytes + label, rest.size);
  return equal(rest, type_);
}

template <alloc::allocator Memory>
auto browse_table<Memory>::new_place(const io::ipv6_address& from, time::instant now) noexcept
    -> place* {
  std::size_t theirs = 0;
  if (most_ != no_limit)
    for (const place* p = first_; p != nullptr; p = p->next)
      theirs += p->from == from ? 1u : 0u;
  // A source that has its share gets only a place that it has already.
  const bool share_used = theirs >= (std::size_t{most_} + 1u) / 2;
  if (share_used || count_ >= most_) {
    place* oldest = nullptr;
    for (place* p = first_; p != nullptr; p = p->next)
      if (!p->told && !p->whole(now) && (!share_used || p->from == from) &&
          (oldest == nullptr || p->lacking_since < oldest->lacking_since))
        oldest = p;
    if (oldest == nullptr) {
      ++stats_.left_out;
      return nullptr;
    }
    drop(oldest);
    ++stats_.pushed_out;
  }
  void* const block = memory_.allocate(sizeof(place), alignof(place));
  if (block == nullptr) {
    ++stats_.left_out;
    ++stats_.no_memory;
    return nullptr;
  }
  auto* const p = ::new (block) place{};
  p->from = from;
  p->text_by = texts_ ? time::instant::max() : time::instant{};
  p->serial = ++last_serial_;
  place** at = &first_;
  while (*at != nullptr)
    at = &(*at)->next;
  *at = p;
  ++count_;
  return p;
}

template <alloc::allocator Memory>
void browse_table<Memory>::heard(std::span<const std::byte> message, const io::ipv6_address& from,
                                 time::instant now) noexcept {
  dns::reader r(message);
  const auto h = r.read_header();
  if (!h) {
    ++stats_.malformed;
    return;
  }
  if (h->opcode() != 0 || (h->flags & 0xf) != 0) // silently ignored (18.3, 18.11)
    return;
  sweep(now);
  if (h->is_response())
    heard_response(r, *h, message, from, now);
  else
    heard_query(r, *h, message, now);
  sweep(now);
}

template <alloc::allocator Memory>
void browse_table<Memory>::heard_response(dns::reader r, const dns::header& h,
                                          std::span<const std::byte> message,
                                          const io::ipv6_address& from,
                                          time::instant now) noexcept {
  for (unsigned i = 0; i < h.qdcount; ++i) {
    dns::reader::question q;
    if (!r.read_question(q)) {
      ++stats_.malformed;
      return;
    }
  }
  const unsigned records = unsigned{h.ancount} + h.nscount + h.arcount;
  // The records of one message come in any order: first the services, then their hosts, then
  // the hosts' addresses. Those already known are refreshed before others can replace them,
  // so that a host with two addresses does not seem to move with each message.
  enum : std::uint8_t { pointers, services, known_addresses, new_addresses, passes };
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
      if (pass == pointers && rr.type == dns::type_ptr)
        on_pointer(message, rr, from, now);
      else if (pass == services && rr.type == dns::type_srv)
        on_service(message, rr, now);
      else if (pass == services && rr.type == dns::type_txt && texts_)
        on_text(rr, now);
      else if (pass >= known_addresses && rr.type == dns::type_a)
        on_address(rr, pass == new_addresses, now);
      else if (pass >= known_addresses && rr.type == dns::type_aaaa && ipv6_)
        on_address6(rr, pass == new_addresses, now);
    }
  }
}

template <alloc::allocator Memory>
void browse_table<Memory>::on_pointer(std::span<const std::byte> message,
                                      const dns::reader::record& rr, const io::ipv6_address& from,
                                      time::instant now) noexcept {
  dns::name instance;
  if (!equal(rr.rname, type_) || !detail::name_in_data(message, rr.rdata, 0, instance) ||
      !is_instance(instance))
    return;
  place* p = find(instance);
  if (p == nullptr) {
    if (rr.ttl == 0 || rr.ttl > 0x7fffffffu)
      return;
    p = new_place(from, now);
    if (p == nullptr)
      return;
    std::memcpy(p->label, instance.bytes, 1u + instance.bytes[0]);
  }
  believe(p->ptr, rr.ttl, now);
}

template <alloc::allocator Memory>
void browse_table<Memory>::on_service(std::span<const std::byte> message,
                                      const dns::reader::record& rr, time::instant now) noexcept {
  if (!is_instance(rr.rname))
    return;
  place* const p = find(rr.rname);
  dns::name host; // the root as the host means "not here" (RFC 2782)
  if (p == nullptr || !detail::name_in_data(message, rr.rdata, 6, host) || host.size <= 1)
    return;
  const std::uint16_t offered_at = load_be16(rr.rdata.data() + 4); // its port
  if (offered_at == 0) // it keeps the name for a service that it does not offer (RFC 6763 8)
    return;
  const bool same_host = equal(host, p->host);
  if (same_host && offered_at == p->port) {
    believe(p->srv, rr.ttl, now);
    return;
  }
  // Another host or port replaces what is known only with the cache-flush bit, and only what
  // is older than a second (10.2).
  const bool replaces =
      (rr.rclass & detail::flush_bit) != 0 && now - p->srv.heard > time::seconds(1);
  if (rr.ttl == 0 || (p->srv.alive(now) && !replaces))
    return;
  p->port = offered_at;
  believe(p->srv, rr.ttl, now);
  if (same_host)
    return;
  p->host = host;
  p->host_new = true;
  take_addresses(*p, now);
}

template <alloc::allocator Memory>
void browse_table<Memory>::take_addresses(place& p, time::instant now) noexcept {
  p.addr = p.addr6 = p.addr_local = {};
  for (const place* other = first_; other != nullptr; other = other->next)
    if (other != &p && other->located(now) && equal(other->host, p.host)) {
      p.addr = other->addr;
      p.address = other->address;
      p.addr6 = other->addr6;
      p.address6 = other->address6;
      p.addr_local = other->addr_local;
      p.link_local = other->link_local;
      return;
    }
}

template <alloc::allocator Memory>
void browse_table<Memory>::on_text(const dns::reader::record& rr, time::instant now) noexcept {
  if (!is_instance(rr.rname))
    return;
  place* const p = find(rr.rname);
  if (p == nullptr)
    return;
  const bool heard_before = p->said.ttl != 0;
  if (heard_before && std::ranges::equal(rr.rdata, std::span(p->text_data, p->text_size))) {
    believe(p->said, rr.ttl, now);
    return;
  }
  const bool replaces =
      (rr.rclass & detail::flush_bit) != 0 && now - p->said.heard > time::seconds(1);
  if (rr.ttl == 0 || (p->said.alive(now) && !replaces))
    return;
  std::byte* data = nullptr;
  if (!rr.rdata.empty()) {
    data = static_cast<std::byte*>(memory_.allocate(rr.rdata.size(), 1));
    if (data == nullptr) { // it is asked for again
      ++stats_.no_memory;
      return;
    }
    std::memcpy(data, rr.rdata.data(), rr.rdata.size());
  }
  if (p->text_data != nullptr)
    memory_.deallocate(p->text_data, p->text_size, 1);
  p->text_data = data;
  p->text_size = static_cast<std::uint16_t>(rr.rdata.size());
  p->text_by = {};
  p->text_new = true;
  believe(p->said, rr.ttl, now);
}

template <alloc::allocator Memory>
template <class Address>
void browse_table<Memory>::on_address_of(const Address& address, Address& held, record_life& life,
                                         const dns::reader::record& rr, bool replace,
                                         time::instant now) noexcept {
  const bool known = life.alive(now) && held == address;
  if (!replace) {
    if (known)
      believe(life, rr.ttl, now);
    return;
  }
  const bool may_replace =
      (rr.rclass & detail::flush_bit) != 0 && now - life.heard > time::seconds(1);
  if (known || rr.ttl == 0 || !detail::reachable_address(address) ||
      (life.alive(now) && !may_replace))
    return;
  held = address;
  believe(life, rr.ttl, now);
}

template <alloc::allocator Memory>
void browse_table<Memory>::on_address(const dns::reader::record& rr, bool replace,
                                      time::instant now) noexcept {
  if (rr.rdata.size() != 4)
    return;
  const io::ipv4_address address{load_be32(rr.rdata.data())};
  for (place* p = first_; p != nullptr; p = p->next)
    if (equal(rr.rname, p->host))
      on_address_of(address, p->address, p->addr, rr, replace, now);
}

template <alloc::allocator Memory>
void browse_table<Memory>::on_address6(const dns::reader::record& rr, bool replace,
                                       time::instant now) noexcept {
  io::ipv6_address address;
  if (rr.rdata.size() != address.bytes.size())
    return;
  std::memcpy(address.bytes.data(), rr.rdata.data(), address.bytes.size());
  for (place* p = first_; p != nullptr; p = p->next)
    if (equal(rr.rname, p->host)) {
      if (address.is_link_local())
        on_address_of(address, p->link_local, p->addr_local, rr, replace, now);
      else
        on_address_of(address, p->address6, p->addr6, rr, replace, now);
    }
}

template <alloc::allocator Memory>
void browse_table<Memory>::heard_query(dns::reader r, const dns::header& h,
                                       std::span<const std::byte> message,
                                       time::instant now) noexcept {
  // The rest of a truncated query's known answers is in messages to come (7.2).
  bool ours = false;
  for (unsigned i = 0; i < h.qdcount; ++i) {
    dns::reader::question q;
    if (!r.read_question(q)) {
      ++stats_.malformed;
      return;
    }
    // One that asks for unicast answers (5.4) brings none to us.
    ours = ours || (q.type == dns::type_ptr && q.qclass == dns::class_in && equal(q.qname, type_));
  }
  if (!ours || (h.flags & detail::truncated_flag) != 0)
    return;
  // An answer that it knows and we do not would be kept from us (7.3).
  for (unsigned i = 0; i < h.ancount; ++i) {
    dns::reader::record rr;
    if (!r.read_record(rr)) {
      ++stats_.malformed;
      return;
    }
    if (rr.type != dns::type_ptr || !equal(rr.rname, type_))
      continue;
    dns::name instance;
    if (!detail::name_in_data(message, rr.rdata, 0, instance) || !is_instance(instance))
      return;
    const place* const p = find(instance);
    if (p == nullptr || !known_answer(*p, now))
      return;
  }
  // Ours is planned for this second: it counts as asked.
  if (type_due(now + time::seconds(1))) {
    ++stats_.suppressed;
    type_asked(now, now + time::seconds(1));
  }
}

template <alloc::allocator Memory>
bool browse_table<Memory>::type_due(time::instant by) const noexcept {
  if (ask_type_ <= by)
    return true;
  for (const place* p = first_; p != nullptr; p = p->next)
    if (p->ptr.ask_at <= by)
      return true;
  return false;
}

template <alloc::allocator Memory>
void browse_table<Memory>::type_asked(time::instant now, time::instant by) noexcept {
  if (ask_type_ <= by) {
    ask_type_ = now + type_wait_;
    type_wait_ = std::min(type_wait_ * 2, time::seconds(3600)); // (5.2)
  }
  for (place* p = first_; p != nullptr; p = p->next)
    if (p->ptr.ask_at <= by) {
      ++p->ptr.asked;
      plan_refresh(p->ptr);
    }
}

template <alloc::allocator Memory>
bool browse_table<Memory>::known_answer(const place& p, time::instant now) noexcept {
  return p.ptr.alive(now) && !p.ptr.doubted && (p.ptr.until - now) * 2 >= time::seconds(p.ptr.ttl);
}

template <alloc::allocator Memory>
std::uint16_t browse_table<Memory>::write_known(dns::writer& w, std::size_t room,
                                                time::instant now) noexcept {
  std::uint16_t written = 0;
  more_known_ = false;
  for (const place* p = first_; p != nullptr; p = p->next) {
    if (p->serial <= known_until_ || !known_answer(*p, now))
      continue;
    const dns::name instance = instance_name(*p);
    if (w.size() + type_.size + 10 + instance.size > room) {
      more_known_ = true;
      return written;
    }
    w.write_record(type_, dns::type_ptr, dns::class_in,
                   static_cast<std::uint32_t>((p->ptr.until - now).ns / 1'000'000'000),
                   std::as_bytes(std::span(instance.bytes, instance.size)));
    known_until_ = p->serial;
    ++written;
  }
  return written;
}

template <alloc::allocator Memory>
template <class Ask>
bool browse_table<Memory>::ask_missing_parts(place& p, Ask ask, time::instant now) noexcept {
  bool asked = false;
  if (!p.srv.alive(now)) {
    asked = ask(instance_name(p), dns::type_srv);
  } else if (!p.located(now)) {
    asked = ask(p.host, dns::type_a);
    if (ipv6_)
      asked = ask(p.host, dns::type_aaaa) || asked;
  }
  if (lacks_text(p, now) && ask(instance_name(p), dns::type_txt)) {
    asked = true;
    // Who does not answer the second question either has none (RFC 6763 6.1).
    if (p.text_by == time::instant::max() && ++p.text_asked == 2)
      p.text_by = now + time::milliseconds(250); // twice the time that an answer may take (6)
  }
  return asked;
}

template <alloc::allocator Memory>
std::size_t browse_table<Memory>::write_question(std::span<std::byte> out,
                                                 time::instant now) noexcept {
  sweep(now);
  dns::writer w(out);
  dns::header head;
  w.write_header(head); // its room; the counts are known at the end
  const auto ask = [&](const dns::name& name, std::uint16_t type) noexcept {
    if (w.size() + name.size + 4 > out.size())
      return false; // it stays due, for the next message
    w.write_question(name, type, dns::class_in);
    ++head.qdcount;
    return true;
  };
  if (more_known_) {
    head.ancount = write_known(w, out.size(), now);
    if (head.ancount == 0 && !more_known_)
      return write_question(out, now); // they ended meanwhile
  } else {
    const bool type = type_due(now) && ask(type_, dns::type_ptr);
    if (type)
      type_asked(now, now);
    for (place* p = first_; p != nullptr; p = p->next) {
      if (refresh_due(p->srv, now) && ask(instance_name(*p), dns::type_srv))
        refreshed(p->srv);
      if (refresh_due(p->said, now) && ask(instance_name(*p), dns::type_txt))
        refreshed(p->said);
      if (refresh_due(p->addr, now) && ask(p->host, dns::type_a))
        refreshed(p->addr);
      if ((refresh_due(p->addr6, now) || refresh_due(p->addr_local, now)) &&
          ask(p->host, dns::type_aaaa))
        for (record_life* life : {&p->addr6, &p->addr_local})
          if (refresh_due(*life, now))
            refreshed(*life);
      if (p->ask_missing <= now && missing_allowed() <= now && ask_missing_parts(*p, ask, now)) {
        missing_paid_ = std::max(missing_paid_, now) + question_gap;
        p->ask_missing = now + p->missing_wait;
        p->missing_wait = std::min(p->missing_wait * 2, time::seconds(3600));
      }
    }
    if (head.qdcount == 0)
      return 0;
    if (type) {
      known_until_ = 0;
      head.ancount = write_known(w, out.size(), now);
    }
  }
  if (more_known_)
    head.flags |= detail::truncated_flag;
  dns::writer(out).write_header(head);
  ++stats_.questions;
  return w.ok() ? w.size() : 0;
}

template <alloc::allocator Memory>
void browse_table<Memory>::tell(place& p, time::instant now) noexcept {
  p.told = p.whole(now);
  if (!p.told)
    return;
  p.host_new = p.text_new = false;
  p.told_at = p.addresses(now);
  p.told_port = p.port;
}

template <alloc::allocator Memory>
std::optional<service_news> browse_table<Memory>::take_news(time::instant now) noexcept {
  sweep(now);
  for (place* p = first_; p != nullptr; p = p->next) {
    if (!has_news(*p, now))
      continue;
    const service_change what = !p->whole(now) ? service_change::gone
                                : p->told      ? service_change::moved
                                               : service_change::came;
    const service_news news = news_of(*p, what, now);
    tell(*p, now);
    return news;
  }
  return std::nullopt;
}

template <alloc::allocator Memory>
bool browse_table<Memory>::take_all_news(time::instant now) noexcept {
  sweep(now);
  bool any = false;
  for (place* p = first_; p != nullptr; p = p->next)
    if (has_news(*p, now)) {
      any = true;
      tell(*p, now);
    }
  return any;
}

template <alloc::allocator Memory>
time::instant browse_table<Memory>::next_question(time::instant now) const noexcept {
  if (more_known_)
    return now;
  time::instant due = ask_type_;
  for (const place* p = first_; p != nullptr; p = p->next) {
    due = std::min(due, p->ptr.ask_at);
    if (p->text_by > now)
      due = std::min(due, p->text_by);
    for (const record_life* life : {&p->srv, &p->said, &p->addr, &p->addr6, &p->addr_local})
      if (life->alive(now))
        due = std::min(due, life->ask_at);
    if (p->ask_missing != time::instant::max())
      due = std::min(due, std::max(p->ask_missing, missing_allowed()));
  }
  return std::max(due, now);
}

template <alloc::allocator Memory>
time::instant browse_table<Memory>::next_news(time::instant now) const noexcept {
  time::instant due = time::instant::max();
  for (const place* p = first_; p != nullptr; p = p->next) {
    if (has_news(*p, now))
      return now;
    if (!p->told)
      continue;
    // Then it is whole: when it stops to be, or loses one of its addresses.
    due = std::min({due, p->ptr.until, p->srv.until});
    for (const record_life* life : {&p->addr, &p->addr6, &p->addr_local})
      if (life->alive(now))
        due = std::min(due, life->until);
  }
  return due;
}

template <alloc::allocator Memory>
service_news browse_table<Memory>::news_of(const place& p, service_change what,
                                           time::instant now) noexcept {
  service_news out;
  const bool gone = what == service_change::gone;
  const host_addresses at = gone ? p.told_at : p.addresses(now);
  out.what = what;
  out.port = gone ? p.told_port : p.port;
  out.address = at.four;
  out.address6 = at.six;
  out.link_local = at.link_local;
  out.label_size = p.label[0];
  std::memcpy(out.label_bytes.data(), p.label + 1, p.label[0]);
  shown_text({p.label + 1, p.label[0]}, out.name);
  shown_name(p.host, out.host);
  return out;
}

} // namespace vtr::mdns
