// The bodies of mdns::responder's member functions for a received message and its answer:
// conflicts, probe tie-breaks, known-answer suppression, rate limits and deferred answers
// (vtr/mdns/responder.hpp, which declares them with their contracts). Part of
// responder.hpp, which includes it after the class; included first, it includes
// responder.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/mdns/responder.hpp> // IWYU pragma: keep

namespace vtr::mdns {

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
auto responder<Socket, Timers, Observer, Frames, MaxServices>::answer_counts(const plan& p) noexcept
    -> counts {
  unsigned an = count(p.recs) + (p.recs == 0 && p.nsec ? 1u : 0u);
  unsigned ar = p.recs != 0 ? 1 + count(p.extra) : count(p.extra);
  if constexpr (with_services) {
    an += static_cast<unsigned>(std::popcount(p.svc.recs) + std::popcount(p.svc.nsec));
    ar += static_cast<unsigned>(std::popcount(p.svc.extra & ~p.svc.recs));
  }
  return {static_cast<std::uint16_t>(an), static_cast<std::uint16_t>(ar)};
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
void responder<Socket, Timers, Observer, Frames, MaxServices>::write_answer(
    dns::writer& w, const plan& p, bool flush, std::uint32_t ttl_cap) noexcept {
  const auto cls = static_cast<std::uint16_t>(dns::class_in | (flush ? cache_flush : 0));
  const std::uint32_t ttl = std::min(cfg_.ttl, ttl_cap);
  if (p.recs != 0)
    write_records(w, name_, address_, p.recs, cls, ttl);
  else if (p.nsec)
    w.write_record(name_, dns::type_nsec, cls, ttl, nsec_rdata());
  if constexpr (with_services) {
    write_services(w, p.svc.recs, flush, ttl_cap, false);
    for (std::size_t s = 0; s < svc_.n; ++s)
      if (p.svc.nsec & (1u << s))
        w.write_record(svc_.s[s].instance, dns::type_nsec, cls, std::min(service_ttl, ttl_cap),
                       service_nsec_rdata(svc_.s[s].instance));
  }
  if (p.recs != 0)
    w.write_record(name_, dns::type_nsec, cls, ttl, nsec_rdata());
  write_records(w, name_, address_, p.extra, cls, ttl);
  if constexpr (with_services)
    write_services(w, p.svc.extra & ~p.svc.recs, flush, ttl_cap, false);
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
bool responder<Socket, Timers, Observer, Frames, MaxServices>::rival_wins(
    std::span<proposed> rival) const noexcept {
  std::array<proposed, 1 + max_ipv6_addresses> own{};
  std::size_t n = 0;
  if (!address_.v4.is_any()) {
    own[n] = {dns::type_a, 4, {}};
    store_be32(own[n++].data, address_.v4.value);
  }
  if constexpr (dual_stack) {
    for (unsigned i = 0; i < address_.n6; ++i) {
      own[n] = {dns::type_aaaa, 16, {}};
      std::memcpy(own[n++].data, address_.v6[i].bytes.data(), 16);
    }
  }
  std::sort(rival.begin(), rival.end(), proposed_less);
  for (std::size_t i = 0; i < n && i < rival.size(); ++i) {
    if (proposed_less(own[i], rival[i]))
      return true;
    if (proposed_less(rival[i], own[i]))
      return false;
  }
  return rival.size() > n;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
std::size_t responder<Socket, Timers, Observer, Frames, MaxServices>::canonical_rdata(
    std::span<const std::byte> msg, const dns::reader::record& rr, std::byte* out,
    std::size_t room) noexcept {
  if (rr.rdata.size() < 7 || room < 6 + dns::max_name + 1)
    return 0;
  std::memcpy(out, rr.rdata.data(), 6);
  dns::reader r(msg);
  r.seek(static_cast<std::size_t>(rr.rdata.data() - msg.data()) + 6);
  dns::name target;
  if (!r.read_name(target))
    return 0;
  std::memcpy(out + 6, target.bytes, target.size);
  return 6 + target.size;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
bool responder<Socket, Timers, Observer, Frames, MaxServices>::same_service_data(
    std::span<const std::byte> msg, const dns::reader::record& rr, std::size_t s) const noexcept {
  if constexpr (with_services) {
    const service& d = *svc_.s[s].def;
    if (rr.type == dns::type_txt) {
      const auto t = txt_of(d);
      return rr.rdata.size() == t.size() && std::memcmp(rr.rdata.data(), t.data(), t.size()) == 0;
    }
    std::byte got[6 + dns::max_name + 1];
    const std::size_t n = canonical_rdata(msg, rr, got, sizeof got);
    if (n < 7 || load_be16(got) != 0 || load_be16(got + 2) != 0 || load_be16(got + 4) != d.port)
      return false;
    dns::name target;
    std::memcpy(target.bytes, got + 6, n - 6);
    target.size = n - 6;
    return equal(target, name_);
  } else {
    (void)msg, (void)rr, (void)s;
    return true;
  }
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
bool responder<Socket, Timers, Observer, Frames, MaxServices>::service_rival_wins(
    std::span<const std::byte> msg, std::size_t s,
    std::span<const dns::reader::record> rival) const noexcept {
  if constexpr (with_services) {
    // An SRV's rdata is expanded into `buf`; any other record's (a TXT of any length) is
    // compared where it lies.
    struct item {
      std::uint16_t type;
      std::size_t size;
      const std::byte* ext; // the data where it lies, or null: in `buf` (moves with it)
      std::byte buf[6 + dns::max_name + 1];
      [[nodiscard]] const std::byte* data() const noexcept { return ext ? ext : buf; }
    };
    std::array<item, 4> theirs{};
    std::size_t n = 0;
    for (const auto& rr : rival)
      if (n < theirs.size()) {
        item& it = theirs[n++];
        it.type = rr.type;
        if (rr.type == dns::type_srv) {
          it.size = canonical_rdata(msg, rr, it.buf, sizeof it.buf);
        } else {
          it.size = rr.rdata.size();
          it.ext = rr.rdata.data();
        }
      }
    const auto less = [](const item& a, const item& b) {
      if (a.type != b.type)
        return a.type < b.type;
      const int c = std::memcmp(a.data(), b.data(), std::min(a.size, b.size));
      return c != 0 ? c < 0 : a.size < b.size;
    };
    std::sort(theirs.begin(), theirs.begin() + static_cast<std::ptrdiff_t>(n), less);
    std::array<item, 2> own{}; // TXT (16) sorts before SRV (33)
    const auto t = txt_of(*svc_.s[s].def);
    own[0].type = dns::type_txt;
    own[0].size = t.size();
    own[0].ext = t.data();
    own[1].type = dns::type_srv;
    own[1].size = srv_rdata(own[1].buf, svc_.s[s].def->port, name_);
    for (std::size_t i = 0; i < own.size() && i < n; ++i) {
      if (less(own[i], theirs[i]))
        return true;
      if (less(theirs[i], own[i]))
        return false;
    }
    return n > own.size();
  } else {
    (void)msg, (void)s, (void)rival;
    return false;
  }
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
bool responder<Socket, Timers, Observer, Frames, MaxServices>::any_service_rival_wins(
    std::span<const std::byte> msg, std::size_t at, unsigned count) const noexcept {
  if constexpr (with_services) {
    for (std::size_t s = 0; s < svc_.n; ++s) {
      std::array<dns::reader::record, 4> its{};
      std::size_t k = 0;
      dns::reader r(msg);
      r.seek(at);
      for (unsigned i = 0; i < count; ++i) {
        dns::reader::record rr;
        if (!r.read_record(rr))
          break;
        if (equal(rr.rname, svc_.s[s].instance) && k < its.size())
          its[k++] = rr;
      }
      if (k > 0 && service_rival_wins(msg, s, {its.data(), k}))
        return true;
    }
  } else {
    (void)msg, (void)at, (void)count;
  }
  return false;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
auto responder<Socket, Timers, Observer, Frames, MaxServices>::handle(
    std::allocator_arg_t, handle_frames&, std::span<const std::byte> msg, endpoint from,
    address_type to) -> vtr::task<verdict> {
  dns::reader r(msg);
  auto h = r.read_header();
  if (!h) {
    ++stats_.malformed;
    co_return verdict::none;
  }
  // Nonzero OPCODE or RCODE: silently ignored (RFC 6762 18.3, 18.11).
  if (h->opcode() != 0 || (h->flags & 0xf) != 0) {
    ++stats_.ignored;
    co_return verdict::none;
  }
  // Sent to us by unicast: only from the local subnet (5.5, 11). The backend may not
  // report the destination (any()); then the message is taken as multicast.
  const bool unicast = !to.is_any() && !is_group(to);
  if (unicast && !on_link(from.address())) {
    ++stats_.ignored;
    co_return verdict::none;
  }
  const unsigned fam = family_of(from.address());
  if (h->is_response()) {
    // Responses come from port 5353 (6); unicast ones only answer our QU probe of the
    // last two seconds (6). Conflicts before our first probe are stale (8.1).
    if (from.port() != port || (unicast && (last_qu_ == time::instant{} ||
                                            timers_->now() - last_qu_ > time::seconds(2)))) {
      ++stats_.ignored;
      co_return verdict::none;
    }
    // Anyone else claiming our name with a record of a type we own whose data is not
    // ours (and a live TTL; a goodbye is no claim) is a conflict: while probing it
    // defends the name, so we rename; after probing we probe again (RFC 6762 9). The
    // same for an instance name's SRV and TXT.
    for (unsigned i = 0; i < h->qdcount; ++i) {
      dns::reader::question q;
      if (!r.read_question(q))
        co_return verdict::none;
    }
    const unsigned records = h->ancount + h->nscount + h->arcount;
    const bool live = state_ != state::waiting_address && !(state_ == state::probing && step_ == 0);
    for (unsigned i = 0; i < records; ++i) {
      dns::reader::record rr;
      if (!r.read_record(rr))
        break;
      if (rr.ttl == 0 || !live)
        continue;
      // A record of another class is no claim on ours (9: name, rrtype and rrclass), nor
      // is an address record of the wrong size (malformed).
      if ((rr.rclass & 0x7fff) != dns::class_in ||
          (rr.type == dns::type_a && rr.rdata.size() != 4) ||
          (rr.type == dns::type_aaaa && rr.rdata.size() != 16))
        continue;
      if constexpr (with_services) {
        if (rr.type == dns::type_srv || rr.type == dns::type_txt) {
          for (std::size_t s = 0; s < svc_.n; ++s)
            if (equal(rr.rname, svc_.s[s].instance) && !same_service_data(msg, rr, s)) {
              conflict_service_ = s;
              co_return state_ == state::probing ? verdict::rename_service : verdict::reprobe;
            }
          continue;
        }
      }
      if (!equal(rr.rname, name_))
        continue;
      const std::optional<mask> mine = ours(rr);
      if (!mine)
        co_return state_ == state::probing ? verdict::rename : verdict::reprobe;
      // Our own record from another responder with less than half its TTL: announce
      // it, so caches hold the true TTL (6.6).
      if (*mine != 0 && state_ == state::serving && rr.ttl < cfg_.ttl / 2) {
        ++stats_.refreshed;
        plan p{};
        p.recs = *mine;
        defer(timers_->now(), fam, std::nullopt, p);
      }
    }
    co_return verdict::none;
  }
  ++stats_.queries;
  const mask all = records_of(address_);
  mask asked = 0;
  svc_mask svc_asked = 0;
  std::uint8_t svc_nsec = 0;
  bool want_nsec = false, qu = false, any_query = false;
  dns::reader::question match;
  for (unsigned i = 0; i < h->qdcount; ++i) {
    dns::reader::question q;
    if (!r.read_question(q)) {
      ++stats_.malformed;
      co_return verdict::none;
    }
    const auto cls = static_cast<std::uint16_t>(q.qclass & 0x7fff);
    if (cls != dns::class_in && cls != dns::class_any)
      continue;
    bool ours_q = false;
    if (equal(q.qname, name_)) {
      ours_q = true;
      if (q.type == dns::type_any) {
        asked |= all;
        any_query = true;
      } else if (q.type == dns::type_a && (all & a_bit)) {
        asked |= a_bit;
      } else if (q.type == dns::type_aaaa && (all & aaaa_bits)) {
        asked |= all & aaaa_bits;
      } else {
        want_nsec = true; // a type we do not have (AAAA on IPv4, TXT, ...)
      }
    }
    if constexpr (with_services) {
      const bool ptr = q.type == dns::type_ptr || q.type == dns::type_any;
      for (std::size_t s = 0; s < svc_.n; ++s) {
        const detail::service_entry& e = svc_.s[s];
        if (equal(q.qname, e.instance)) {
          ours_q = true;
          if (q.type == dns::type_any) {
            svc_asked |= svc_bit(s, svc_srv) | svc_bit(s, svc_txt);
            any_query = true;
          } else if (q.type == dns::type_srv) {
            svc_asked |= svc_bit(s, svc_srv);
          } else if (q.type == dns::type_txt) {
            svc_asked |= svc_bit(s, svc_txt);
          } else {
            svc_nsec |= static_cast<std::uint8_t>(1u << s);
          }
        } else if (ptr && equal(q.qname, e.type_name)) {
          ours_q = true;
          svc_asked |= svc_bit(s, svc_ptr);
        } else if (ptr && e.lists_type && equal(q.qname, svc_.enumeration)) {
          ours_q = true;
          svc_asked |= svc_bit(s, svc_enum);
        }
      }
    }
    if (!ours_q)
      continue;
    qu |= (q.qclass & unicast_response) != 0;
    match = q;
  }
  // Known answers (and, for probes, the authority section's proposed records).
  const bool truncated = (h->flags & 0x0200) != 0; // more known answers follow (7.2)
  mask known = 0;
  svc_mask svc_known = 0;
  for (unsigned i = 0; i < h->ancount; ++i) {
    dns::reader::record rr;
    if (!r.read_record(rr))
      break;
    if (equal(rr.rname, name_) && rr.ttl >= cfg_.ttl / 2) {
      const std::optional<mask> m = ours(rr);
      if (m)
        known |= *m;
    }
    if constexpr (with_services)
      svc_known |= known_service(msg, rr);
  }
  std::array<proposed, max_rival_records> rivals{};
  std::size_t nrival = 0;
  const std::size_t authority_at = r.offset();
  // A probe proposes records for the unique name it asks about (8.1, 8.2): only such a
  // query is answered as one (at once, 250 ms apart), not any with an authority section.
  bool probe = false;
  for (unsigned i = 0; i < h->nscount; ++i) {
    dns::reader::record rr;
    if (!r.read_record(rr))
      break;
    if (asked != 0 && equal(rr.rname, name_))
      probe = true;
    if constexpr (with_services)
      for (std::size_t s = 0; s < svc_.n; ++s)
        if ((svc_asked & (svc_bit(s, svc_srv) | svc_bit(s, svc_txt))) != 0 &&
            equal(rr.rname, svc_.s[s].instance))
          probe = true;
    const bool address = (rr.type == dns::type_a && rr.rdata.size() == 4) ||
                         (rr.type == dns::type_aaaa && rr.rdata.size() == 16);
    if (address && equal(rr.rname, name_) && nrival < rivals.size()) {
      rivals[nrival].type = rr.type;
      rivals[nrival].size = static_cast<std::uint8_t>(rr.rdata.size());
      std::memcpy(rivals[nrival].data, rr.rdata.data(), rr.rdata.size());
      ++nrival;
    }
  }
  // The instance names' tie-break reads the authority section again, outside this frame.
  const bool svc_rival_wins =
      state_ == state::probing && any_service_rival_wins(msg, authority_at, h->nscount);
  // Known answers continuing a truncated query from the same host take records out of
  // our planned answer, and cancel it when none is left (7.2); further truncated packets
  // extend the wait (18.5).
  if (deferred_.active && deferred_.one_querier && from.address() == deferred_.querier) {
    bool took = (known & deferred_.p.recs) != 0;
    if constexpr (with_services)
      took = took || (svc_known & deferred_.p.svc.recs) != 0;
    if (took) {
      deferred_.p.recs &= static_cast<mask>(~known);
      if constexpr (with_services)
        deferred_.p.svc.recs &= ~svc_known;
      bool left = deferred_.p.recs != 0;
      if constexpr (with_services)
        left = left || deferred_.p.svc.recs != 0;
      if (!left) {
        deferred_.p.nsec = false;
        if constexpr (with_services)
          deferred_.p.svc.nsec = 0;
        deferred_.active = false;
        ++stats_.suppressed;
      }
    } else if (truncated && h->qdcount == 0) {
      deferred_.at =
          timers_->now() + random_between(time::milliseconds(400), time::milliseconds(500));
    }
  }
  if (state_ == state::probing) {
    // Simultaneous probe tie-break (RFC 6762 8.2): the lexicographically later data wins;
    // the loser waits a second and probes again.
    const bool lose = (nrival > 0 && rival_wins({rivals.data(), nrival})) || svc_rival_wins;
    co_return any_query&& lose ? verdict::defer : verdict::none;
  }
  if (state_ == state::waiting_address)
    co_return verdict::none;
  plan p{};
  p.recs = static_cast<mask>(asked & ~known);
  if constexpr (with_services) {
    p.svc.recs = svc_asked & ~svc_known;
    p.svc.nsec = svc_nsec;
    // RFC 6763 12: a PTR answer carries the instance's SRV and TXT and the host's
    // addresses; an SRV answer the addresses.
    for (std::size_t s = 0; s < svc_.n; ++s)
      if (p.svc.recs & svc_bit(s, svc_ptr))
        p.svc.extra |= svc_bit(s, svc_srv) | svc_bit(s, svc_txt);
    p.svc.extra &= ~svc_known; // the querier has them (RFC 6763 12)
  }
  if (asked == 0 && !want_nsec && svc_asked == 0 && svc_nsec == 0)
    co_return verdict::none;
  if (p.recs == 0 && !want_nsec && p.svc.empty()) {
    ++stats_.suppressed;
    co_return verdict::none;
  }
  p.nsec = p.recs == 0 && want_nsec;
  if (p.recs == 0 && want_nsec)
    ++stats_.nsec_answers;
  // The other family's records as additional data (6.2), with an answer of records only;
  // the addresses for a service answer (RFC 6763 12).
  p.extra = p.recs != 0 ? static_cast<mask>(all & ~asked) : mask{0};
  if constexpr (with_services)
    if (p.svc.recs & (svc_ptrs | svc_srvs))
      p.extra |= static_cast<mask>(all & ~p.recs);
  p.extra = static_cast<mask>(p.extra & ~known);
  const counts n = answer_counts(p);
  const bool legacy = from.port() != port;
  if (legacy) {
    ++stats_.legacy_unicast;
    co_await emit(from, [&](dns::writer& w) {
      w.write_header({h->id, dns::flag_qr | dns::flag_aa, 1, n.an, 0, n.ar});
      w.write_question(match.qname, match.type, dns::class_in);
      write_answer(w, p, false, 10);
    });
    co_return verdict::none;
  }
  // A truncated query's answer waits 400-500 ms for the rest of its known answers (7.2);
  // a query of several questions is answered after 20-120 ms (6.3), and so is one with a
  // shared record in its answer (6).
  bool shared = false;
  if constexpr (with_services)
    shared = (p.svc.recs & svc_shared) != 0;
  // A QU question gets a unicast answer only if the records were multicast within a
  // quarter of their TTL; otherwise the answer is multicast to refresh every cache (RFC
  // 6762 5.4).
  qu = qu && multicast_recently(fam, p, timers_->now());
  if (!probe && (truncated || h->qdcount > 1 || shared)) {
    const time::duration d = truncated
                                 ? random_between(time::milliseconds(400), time::milliseconds(500))
                                 : random_between(time::milliseconds(20), time::milliseconds(120));
    ++stats_.deferred;
    defer(timers_->now() + d, fam, qu ? std::optional<endpoint>(from) : std::nullopt, p,
          from.address());
    co_return verdict::none;
  }
  if (qu) {
    ++stats_.answered_unicast;
    co_await emit(from, [&](dns::writer& w) {
      w.write_header({0, dns::flag_qr | dns::flag_aa, 0, n.an, 0, n.ar});
      write_answer(w, p, true, ~std::uint32_t{0});
    });
    co_return verdict::none;
  }
  // At most one multicast answer per record per second (RFC 6762 6), except for probes,
  // which are answered at once so the prober sees its name defended, but not within
  // 250 ms of the record's last multicast (6): the prober's next probe, 250 ms after this
  // one (8.1), gets the answer.
  co_await answer_multicast(timers_->now(), fam, p, probe);
  co_return verdict::none;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
auto responder<Socket, Timers, Observer, Frames, MaxServices>::known_service(
    std::span<const std::byte> msg, const dns::reader::record& rr) const noexcept -> svc_mask {
  svc_mask k = 0;
  if constexpr (with_services) {
    if (rr.type == dns::type_ptr && rr.ttl >= service_ttl / 2) {
      dns::reader pr(msg);
      pr.seek(static_cast<std::size_t>(rr.rdata.data() - msg.data()));
      dns::name target;
      if (!pr.read_name(target))
        return 0;
      for (std::size_t s = 0; s < svc_.n; ++s) {
        const detail::service_entry& e = svc_.s[s];
        if (equal(rr.rname, e.type_name) && equal(target, e.instance))
          k |= svc_bit(s, svc_ptr);
        if (e.lists_type && equal(rr.rname, svc_.enumeration) && equal(target, e.type_name))
          k |= svc_bit(s, svc_enum);
      }
    } else if (rr.type == dns::type_srv || rr.type == dns::type_txt) {
      const std::uint32_t ours_ttl = rr.type == dns::type_srv ? cfg_.ttl : service_ttl;
      if (rr.ttl < ours_ttl / 2)
        return 0;
      for (std::size_t s = 0; s < svc_.n; ++s)
        if (equal(rr.rname, svc_.s[s].instance) && same_service_data(msg, rr, s))
          k |= svc_bit(s, rr.type == dns::type_srv ? svc_srv : svc_txt);
    }
  } else {
    (void)msg, (void)rr;
  }
  return k;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
unsigned responder<Socket, Timers, Observer, Frames, MaxServices>::kinds_of(mask recs,
                                                                            bool nsec) noexcept {
  unsigned k = nsec && recs == 0 ? 1u << kind_nsec : 0u;
  k |= (recs & a_bit) ? 1u << kind_a : 0u;
  if constexpr (dual_stack)
    k |= (recs & aaaa_bits) ? 1u << kind_aaaa : 0u;
  return k;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
void responder<Socket, Timers, Observer, Frames, MaxServices>::mark_multicast(
    unsigned fam, mask recs, bool nsec, const svc_plan& sp, time::instant now) noexcept {
  const unsigned k = kinds_of(recs, nsec);
  for (unsigned i = 0; i < kinds; ++i)
    if (k & (1u << i))
      last_[fam][i] = now;
  if constexpr (with_services)
    for (unsigned b = 0; b < 4 * MaxServices; ++b)
      if (sp.recs & (svc_mask{1} << b))
        svc_.last[fam][b] = now;
  (void)sp;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
bool responder<Socket, Timers, Observer, Frames, MaxServices>::multicast_recently(
    unsigned fam, const plan& p, time::instant now) const noexcept {
  const unsigned k = kinds_of(p.recs, p.nsec);
  const auto recent = [&](time::instant last, std::uint32_t ttl) {
    return last != time::instant{} && now - last < time::seconds(ttl) / 4;
  };
  for (unsigned i = 0; i < kinds; ++i)
    if ((k & (1u << i)) && !recent(last_[fam][i], cfg_.ttl))
      return false;
  if constexpr (with_services)
    for (unsigned b = 0; b < 4 * MaxServices; ++b)
      if ((p.svc.recs & (svc_mask{1} << b)) &&
          !recent(svc_.last[fam][b], b % 4 == svc_srv ? cfg_.ttl : service_ttl))
        return false;
  return true;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
vtr::task<void> responder<Socket, Timers, Observer, Frames, MaxServices>::answer_multicast(
    time::instant now, unsigned fam, plan p, bool probe) {
  { // drop the records multicast on this family within the last second (250 ms for a probe)
    const mask had = p.recs;
    const time::duration window = probe ? time::milliseconds(250) : time::seconds(1);
    const auto recent = [&](time::instant last) {
      return last != time::instant{} && now - last < window;
    };
    if (p.nsec && p.recs == 0 && recent(last_[fam][kind_nsec]))
      p.nsec = false;
    if ((p.recs & a_bit) && recent(last_[fam][kind_a]))
      p.recs &= static_cast<mask>(~a_bit);
    if constexpr (dual_stack)
      if ((p.recs & aaaa_bits) && recent(last_[fam][kind_aaaa]))
        p.recs &= static_cast<mask>(~aaaa_bits);
    if constexpr (with_services)
      for (unsigned b = 0; b < 4 * MaxServices; ++b)
        if ((p.svc.recs & (svc_mask{1} << b)) && recent(svc_.last[fam][b]))
          p.svc.recs &= ~(svc_mask{1} << b);
    // The other family's records went with the host answers they accompanied, unless a
    // service answer still needs the addresses.
    bool needs_addresses = false;
    if constexpr (with_services)
      needs_addresses = (p.svc.recs & (svc_ptrs | svc_srvs)) != 0;
    if (had != 0 && p.recs == 0 && !needs_addresses)
      p.extra = 0;
    if (p.empty()) {
      ++stats_.rate_limited;
      co_return;
    }
  }
  mark_multicast(fam, p.recs, p.nsec, p.svc, now);
  ++stats_.answered_multicast;
  const counts n = answer_counts(p);
  co_await emit(group_of(fam), [&](dns::writer& w) {
    w.write_header({0, dns::flag_qr | dns::flag_aa, 0, n.an, 0, n.ar});
    write_answer(w, p, true, ~std::uint32_t{0});
  });
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
void responder<Socket, Timers, Observer, Frames, MaxServices>::defer(
    time::instant at, unsigned fam, std::optional<endpoint> unicast_to, const plan& p,
    std::optional<address_type> querier) noexcept {
  if (deferred_.active) {
    deferred_.p.recs |= p.recs;
    deferred_.p.extra |= p.extra;
    deferred_.p.nsec = deferred_.p.nsec || p.nsec;
    if constexpr (with_services) {
      deferred_.p.svc.recs |= p.svc.recs;
      deferred_.p.svc.extra |= p.svc.extra;
      deferred_.p.svc.nsec |= p.svc.nsec;
    }
    deferred_.at = std::min(deferred_.at, at);
    deferred_.fams |= static_cast<std::uint8_t>(1u << fam);
    // Answers for two destinations become one multicast answer, which both see; and no
    // one querier's known answers may then take records out of it (7.2 applies to the
    // continuation of one query).
    if (!unicast_to || !(*unicast_to == deferred_.to))
      deferred_.multicast = true;
    if (!querier || !(*querier == deferred_.querier))
      deferred_.one_querier = false;
    return;
  }
  deferred_ = {true,
               !unicast_to,
               static_cast<std::uint8_t>(1u << fam),
               p,
               at,
               unicast_to.value_or(endpoint{}),
               querier.value_or(address_type{}),
               querier.has_value()};
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
vtr::task<void>
responder<Socket, Timers, Observer, Frames, MaxServices>::send_deferred(time::instant now) {
  deferred_answer d = deferred_;
  deferred_.active = false;
  plan p = d.p;
  const mask have = records_of(address_);
  p.recs &= have;
  p.extra = static_cast<mask>(p.extra & have & ~p.recs);
  if (p.recs != 0)
    p.nsec = false; // carried as additional data
  if constexpr (with_services) {
    p.svc.recs &= all_services();
    p.svc.extra &= all_services();
  }
  // Announcing, the names are ours as much as when serving (probing is done; 8.3): a
  // browse planned then is answered.
  if ((state_ != state::serving && state_ != state::announcing) || p.empty())
    co_return;
  if (d.multicast || !multicast_recently(family_of(d.to.address()), p, now)) { // 5.4
    for (unsigned f = 0; f < families; ++f)
      if (d.fams & (1u << f))
        co_await answer_multicast(now, f, p, false);
    co_return;
  }
  ++stats_.answered_unicast;
  const counts n = answer_counts(p);
  co_await emit(d.to, [&](dns::writer& w) {
    w.write_header({0, dns::flag_qr | dns::flag_aa, 0, n.an, 0, n.ar});
    write_answer(w, p, true, ~std::uint32_t{0});
  });
}

} // namespace vtr::mdns
