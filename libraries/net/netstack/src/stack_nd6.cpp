// The stack's IPv6 neighbor discovery (decision 0043; RFC 4861): the neighbor cache and the
// frames waiting on resolution, solicitations and advertisements with duplicate address
// detection (RFC 4862, RFC 7527), router advertisements with their prefixes (address
// autoconfiguration, RFC 4862 5.5.3) and redirects. Reached only through the IPv6 hooks, so
// a stack without IPv6 links none of it.
#include <cstring>
#include <vtr/ip/icmp6.hpp>
#include <vtr/net/detail/stack_internal.hpp>

namespace vtr::net {

using namespace detail;
using namespace internal;
namespace icmp6 = ip::icmp6;
namespace nd = ip::icmp6::nd;

namespace {
// A lifetime in seconds from now; 0xffffffff is forever (RFC 4861 4.6.2).
time::instant lifetime(time::instant now, std::uint32_t seconds) noexcept {
  return seconds == 0xffffffffu ? time::instant::max() : now + time::seconds(seconds);
}
} // namespace

// --- neighbor discovery -----------------------------------------------------------------------
v6::neighbor* stack::v6_neighbor(const io::ipv6_address& ip) noexcept {
  for (auto& n : v6v().neighbors)
    if (n.state != v6::nud::unused && n.ip == ip)
      return &n;
  return nullptr;
}

v6::neighbor& stack::v6_new_neighbor(const io::ipv6_address& ip, time::instant now) noexcept {
  auto v = v6v();
  v6::neighbor* slot = nullptr;
  for (auto& n : v.neighbors)
    if (n.state == v6::nud::unused) {
      slot = &n;
      break;
    }
  if (!slot) { // evict the least recently used, a resolution in progress last
    for (auto& n : v.neighbors)
      if (!slot || (n.state != v6::nud::incomplete &&
                    (slot->state == v6::nud::incomplete || n.used < slot->used)))
        slot = &n;
    ++v.s->st.neighbors_evicted;
    if (slot->state == v6::nud::incomplete)
      v6_flush_pending(slot->ip, nullptr);
  }
  *slot = {};
  slot->ip = ip;
  slot->used = now;
  return *slot;
}

void stack::v6_flush_pending(const io::ipv6_address& ip, const io::mac_address* mac) noexcept {
  for (auto& p : v6v().pending) {
    if (p.frame.empty() || p.next_hop != ip)
      continue;
    if (!mac) {
      p.next_hop = {}; // failed: marked, so a frame parked while they are reported is not
      continue;
    }
    auto b = p.frame.bytes();
    for (int i = 0; i < 6; ++i)
      b[i] = std::byte{mac->bytes[i]};
    (void)send_frame(std::move(p.frame));
  }
  if (mac)
    return;
  // RFC 4861 7.2.2: each packet that waited draws Destination Unreachable code 3; the
  // packets are ours, so the error goes to their upper layer as a received one would.
  for (auto& p : v6v().pending) {
    if (p.frame.empty() || !p.next_hop.is_any())
      continue;
    const vtr::lease f = std::move(p.frame);
    ++v6v().s->st.pending_dropped;
    ++v6v().s->st.address_unreachable;
    const auto pkt = f.bytes().subspan(ethernet::header_size);
    std::array<std::byte, icmp6::header_size + 128> msg{};
    msg[0] = std::byte{icmp6::type::dest_unreachable};
    msg[1] = std::byte{icmp6::unreachable::address};
    const std::size_t quote = std::min(pkt.size(), msg.size() - icmp6::header_size);
    std::memcpy(msg.data() + icmp6::header_size, pkt.data(), quote);
    const auto m = std::span<const std::byte>(msg).first(icmp6::header_size + quote);
    if (auto e = icmp6::parse_error(m, ip::v6::read_address(pkt.data() + 8)))
      on_icmp6_error(*e);
  }
}

void stack::send_ns(const io::ipv6_address& target, const io::ipv6_address& dst,
                    bool dad) noexcept {
  auto v = v6v();
  const io::ipv6_address src = dad ? io::ipv6_address{} : v6_solicit_source(target);
  if (!dad && src.is_any())
    return; // no address to solicit from yet
  std::byte m[32]{};
  std::optional<std::uint64_t> nonce; // enhanced DAD (RFC 7527 4.1)
  if (const v6::address_slot* a = dad ? v6_find_address(target) : nullptr)
    nonce = a->nonce;
  const std::size_t n = nd::write_ns(m, target, dad ? nullptr : &cfg_.mac, nonce);
  ++v.s->st.neighbor_solicitations_sent;
  (void)send_icmp6(std::span(m, n), src, dst, 255);
}

// A queue slot for a frame waiting on `hop` (RFC 4861 7.2.2): a free one; else the oldest
// frame of `hop` itself gives way (the newest replaces the oldest); else the oldest frame of
// the neighbor holding the most, if it holds more than one, so each neighbor resolving keeps
// at least one. Null when every frame belongs to a different neighbor, one each.
v6::pending_frame* stack::v6_pending_slot(const io::ipv6_address& hop) noexcept {
  auto v = v6v();
  v6::pending_frame* oldest_own = nullptr;
  for (auto& p : v.pending) {
    if (p.frame.empty())
      return &p;
    if (p.next_hop == hop && (!oldest_own || p.seq - oldest_own->seq > 0x80000000u))
      oldest_own = &p;
  }
  v6::pending_frame* victim = oldest_own;
  if (!victim) {
    std::size_t most = 1;
    for (auto& p : v.pending) {
      std::size_t n = 0;
      v6::pending_frame* oldest = nullptr;
      for (auto& q : v.pending)
        if (q.next_hop == p.next_hop) {
          ++n;
          if (!oldest || q.seq - oldest->seq > 0x80000000u)
            oldest = &q;
        }
      if (n > most) {
        most = n;
        victim = oldest;
      }
    }
  }
  if (victim) {
    victim->frame.reset();
    ++v.s->st.pending_dropped;
  }
  return victim;
}

io::ipv6_address stack::v6_solicit_source(const io::ipv6_address& hop) noexcept {
  for (const auto& p : v6v().pending) {
    if (p.frame.empty() || p.next_hop != hop)
      continue;
    const auto b = p.frame.bytes();
    if (b.size() < ethernet::header_size + ip::v6::header_size)
      continue;
    const io::ipv6_address src = ip::v6::read_address(b.data() + ethernet::header_size + 8);
    if (const v6::address_slot* a = v6_find_address(src); a && a->usable())
      return src;
  }
  return ipv6_source_for(hop);
}

void stack::send_rs() noexcept {
  auto v = v6v();
  const io::ipv6_address src = ipv6_link_local();
  std::byte m[16]{};
  const std::size_t n = nd::write_rs(m, src.is_any() ? nullptr : &cfg_.mac);
  ++v.s->st.router_solicitations_sent;
  (void)send_icmp6(std::span(m, n), src, all_routers6, 255);
}

void stack::on_ns(const ip::v6::header& h, std::span<const std::byte> msg) noexcept {
  auto v = v6v();
  const auto ns = nd::parse_ns(h, msg);
  if (!ns) {
    ++v.s->st.nd_invalid;
    return;
  }
  v6::address_slot* mine = v6_find_address(ns->target);
  if (!mine || mine->state == v6::address_state::duplicate)
    return; // not for one of our addresses
  if (mine->state == v6::address_state::tentative) {
    // RFC 4862 5.4.3: another node's DAD for the same address makes ours a duplicate; a
    // solicitation from a real address is for resolution and is not answered yet. Our own
    // solicitation, looped back by the link, carries our nonce (RFC 7527 4.2).
    if (h.source.is_any()) {
      if (ns->opts.nonce && *ns->opts.nonce == mine->nonce) {
        ++v.s->st.dad_looped_back;
        return;
      }
      v6_dad_failed(*mine);
    }
    return;
  }
  const time::instant now = clock_.now();
  if (h.source.is_any()) { // another node's DAD for our address: defend (RFC 4861 7.2.4)
    std::byte m[32]{};
    const std::size_t n = nd::write_na(m, ns->target, false, true, cfg_.mac);
    ++v.s->st.neighbor_advertisements_sent;
    (void)send_icmp6(std::span(m, n), ns->target, all_nodes6, 255);
    return;
  }
  // RFC 4861 7.2.3: the source's link-layer address goes into the cache, as stale when it
  // is new or different.
  if (ns->opts.source_link_layer) {
    v6::neighbor* e = v6_neighbor(h.source);
    if (!e) {
      e = &v6_new_neighbor(h.source, now);
      e->mac = *ns->opts.source_link_layer;
      e->state = v6::nud::stale;
    } else if (e->state == v6::nud::incomplete) {
      e->mac = *ns->opts.source_link_layer;
      e->state = v6::nud::stale;
      e->timer = time::instant::max();
      v6_flush_pending(h.source, &e->mac);
    } else if (e->mac != *ns->opts.source_link_layer) {
      e->mac = *ns->opts.source_link_layer;
      e->state = v6::nud::stale;
      e->timer = time::instant::max();
    }
  }
  std::byte m[32]{};
  const std::size_t n = nd::write_na(m, ns->target, true, true, cfg_.mac);
  ++v.s->st.neighbor_advertisements_sent;
  // To the solicitation's source (7.2.4): through the neighbor cache when the source is on
  // the link as we know it, else straight to the link-layer address it gave (it came over
  // the link, though from outside our on-link prefixes).
  const bool off_link = v6_next_hop(h.source).is_any();
  (void)send_icmp6(std::span(m, n), ns->target, h.source, 255, false,
                   off_link && ns->opts.source_link_layer ? &*ns->opts.source_link_layer : nullptr);
}

void stack::on_na(const ip::v6::header& h, std::span<const std::byte> msg) noexcept {
  auto v = v6v();
  const auto na = nd::parse_na(h, msg);
  if (!na) {
    ++v.s->st.nd_invalid;
    return;
  }
  if (v6::address_slot* mine = v6_find_address(na->target)) {
    // RFC 4862 5.4.4: an advertisement for a tentative address means it is a duplicate;
    // for one in use, another node claims it (logged: counted).
    if (mine->state == v6::address_state::tentative) {
      v6_dad_failed(*mine);
    } else if (mine->usable()) {
      ++v.s->st.address_conflicts;
    }
    return;
  }
  v6::neighbor* e = v6_neighbor(na->target);
  if (!e)
    return; // RFC 4861 7.2.5: no entry, no new one
  const time::instant now = clock_.now();
  const auto& lla = na->opts.target_link_layer;
  if (e->state == v6::nud::incomplete) {
    if (!lla)
      return;
    e->mac = *lla;
    e->state = na->solicited ? v6::nud::reachable : v6::nud::stale;
    e->timer = na->solicited ? after_ms(now, v.s->reachable_ms) : time::instant::max();
    e->probes = 0;
    e->router = na->router;
    note_deadline(e->timer);
    v6_flush_pending(e->ip, &e->mac);
    return;
  }
  const bool different = lla && *lla != e->mac;
  if (!na->override_flag && different) {
    if (e->state == v6::nud::reachable) {
      e->state = v6::nud::stale;
      e->timer = time::instant::max();
    }
    return;
  }
  if (lla)
    e->mac = *lla;
  if (na->solicited) {
    e->state = v6::nud::reachable;
    e->timer = after_ms(now, v.s->reachable_ms);
    e->probes = 0;
    note_deadline(e->timer);
  } else if (different) {
    e->state = v6::nud::stale;
    e->timer = time::instant::max();
  }
  if (e->router && !na->router) // no longer a router (7.2.5): out of the router list
    v6_next_hop_gone(e->ip, true);
  e->router = na->router;
}

void stack::on_ra(const ip::v6::header& h, std::span<const std::byte> msg) noexcept {
  auto v = v6v();
  const auto ra = nd::parse_ra(h, msg);
  if (!ra) {
    ++v.s->st.nd_invalid;
    return;
  }
  ++v.s->st.router_advertisements;
  const time::instant now = clock_.now();
  auto& s = *v.s;
  // RFC 4861 6.3.7: once a solicitation went and an advertisement came, no more. One not
  // yet sent still goes, alone.
  if (s.rs_left == v6::max_rtr_solicitations && s.rs_at != time::instant::max()) {
    s.rs_left = 1;
  } else if (s.rs_left < v6::max_rtr_solicitations) {
    s.rs_at = time::instant::max();
    s.rs_left = 0;
  }
  const bool flags_changed = !s.ra_seen || s.ra_managed != ra->managed || s.ra_other != ra->other;
  s.ra_seen = true;
  s.ra_managed = ra->managed;
  s.ra_other = ra->other;
  if (flags_changed && s.flags_hook)
    s.flags_hook(s.flags_ctx);
  if (ra->opts.dns_count != 0 && s.events != nullptr) // RFC 8106 5.1
    s.events->name_servers(s.events_ctx, h.source, {ra->opts.dns, ra->opts.dns_count},
                           ra->opts.dns_lifetime);
  if (ra->hop_limit != 0)
    s.hop_limit = ra->hop_limit;
  if (ra->reachable_time != 0 && ra->reachable_time != s.base_reachable_ms &&
      ra->reachable_time <= 3600000) {
    s.base_reachable_ms = ra->reachable_time;
    v6_randomize_reachable();
  }
  if (ra->retrans_timer != 0)
    s.retrans_ms = ra->retrans_timer;
  if (ra->opts.mtu && *ra->opts.mtu >= ip::v6::minimum_mtu && *ra->opts.mtu <= caps_.mtu &&
      *ra->opts.mtu != s.link_mtu) {
    s.link_mtu = static_cast<std::uint16_t>(*ra->opts.mtu);
    v6_apply_path_mtu(nullptr); // the connections' segments follow the link
  }
  // The default router list (6.3.4).
  v6::router* r = nullptr;
  for (auto& e : v.routers)
    if (!e.ip.is_any() && e.ip == h.source)
      r = &e;
  if (ra->router_lifetime == 0) {
    if (r)
      v6_next_hop_gone(h.source, true);
  } else {
    if (!r)
      for (auto& e : v.routers)
        if (e.ip.is_any()) {
          r = &e;
          break;
        }
    if (r) {
      r->ip = h.source;
      r->until = now + time::seconds(ra->router_lifetime);
      note_deadline(r->until);
    }
  }
  // The router's link-layer address (6.3.4: stale when new or changed).
  if (ra->opts.source_link_layer) {
    v6::neighbor* e = v6_neighbor(h.source);
    if (!e) {
      e = &v6_new_neighbor(h.source, now);
      e->mac = *ra->opts.source_link_layer;
      e->state = v6::nud::stale;
    } else if (e->state == v6::nud::incomplete || e->mac != *ra->opts.source_link_layer) {
      const bool was_incomplete = e->state == v6::nud::incomplete;
      e->mac = *ra->opts.source_link_layer;
      e->state = v6::nud::stale;
      e->timer = time::instant::max();
      if (was_incomplete)
        v6_flush_pending(h.source, &e->mac);
    }
    e->router = true;
  } else if (v6::neighbor* e = v6_neighbor(h.source)) {
    e->router = true;
  }
  // Prefixes: on-link ones (6.3.4) and autonomous ones (RFC 4862 5.5.3), every one the
  // advertisement carries.
  nd::for_each_prefix(msg.subspan(16), [&](const nd::prefix_info& pi) {
    v6_on_prefix(pi, now, h.destination.is_multicast());
  });
}

void stack::v6_on_prefix(const nd::prefix_info& pi, time::instant now, bool multicast_ra) noexcept {
  auto v = v6v();
  auto& s = *v.s;
  if (pi.prefix.is_link_local() || pi.prefix.is_multicast() || pi.length > 128 ||
      pi.preferred_lifetime > pi.valid_lifetime) {
    ++s.st.prefixes_ignored;
    return;
  }
  if (pi.on_link) {
    v6::prefix* p = nullptr;
    for (auto& e : v.prefixes)
      if (e.length == pi.length && e.prefix.matches(pi.prefix, pi.length))
        p = &e;
    if (pi.valid_lifetime == 0) {
      if (p)
        *p = {};
    } else {
      if (!p)
        for (auto& e : v.prefixes)
          if (e.length == 0) {
            p = &e;
            break;
          }
      if (p) {
        p->prefix = pi.prefix;
        p->length = pi.length;
        p->until = lifetime(now, pi.valid_lifetime);
        note_deadline(p->until);
      } else {
        ++s.st.prefixes_ignored;
      }
    }
  }
  if (!pi.autonomous)
    return;
  if (pi.length != 64) { // an identifier is 64 bits on Ethernet (RFC 4862 5.5.3 (d))
    ++s.st.prefixes_ignored;
    return;
  }
  v6::address_slot* existing = nullptr;
  for (auto& a : v.addresses)
    if (a.state != v6::address_state::unused && a.autoconfigured &&
        a.address.matches(pi.prefix, 64))
      existing = &a;
  if (!existing) {
    if (pi.valid_lifetime == 0)
      return;
    // From a multicast advertisement, the detection waits a random delay (5.4.2).
    io::ipv6_address prefix = pi.prefix;
    for (int i = 8; i < 16; ++i)
      prefix.bytes[i] = 0;
    if (!v6_add_stable(prefix, 0, true, lifetime(now, pi.preferred_lifetime),
                       lifetime(now, pi.valid_lifetime), multicast_ra))
      ++s.st.prefixes_ignored;
    return;
  }
  // A duplicate (its identifiers spent, RFC 7217 6) keeps the lifetimes it had: it goes
  // when its valid lifetime ends, and a later advertisement tries the prefix again.
  if (existing->state == v6::address_state::duplicate)
    return;
  // 5.5.3 (e): the preferred lifetime as given; the valid lifetime as given if above
  // two hours or above what remains, else two hours (no shortening by a stray RA).
  existing->preferred_until = lifetime(now, pi.preferred_lifetime);
  if (existing->state == v6::address_state::deprecated && pi.preferred_lifetime != 0)
    existing->state = v6::address_state::preferred;
  const time::instant given = lifetime(now, pi.valid_lifetime);
  if (given > now + v6::two_hours || given > existing->valid_until)
    existing->valid_until = given;
  else if (existing->valid_until > now + v6::two_hours)
    existing->valid_until = now + v6::two_hours;
  note_deadline(std::min(existing->preferred_until, existing->valid_until));
}

void stack::on_redirect(const ip::v6::header& h, std::span<const std::byte> msg) noexcept {
  auto v = v6v();
  const auto r = nd::parse_redirect(h, msg);
  // 8.1: from the current first hop for the destination.
  if (!r || v6_next_hop(r->destination) != h.source) {
    ++v.s->st.nd_invalid;
    return;
  }
  ++v.s->st.redirects;
  auto& d = v6_destination(r->destination);
  d.redirect = r->target;
  d.redirected_by = h.source;
  // 8.3: the target's link-layer address, if given, into the cache.
  if (r->opts.target_link_layer) {
    const time::instant now = clock_.now();
    v6::neighbor* e = v6_neighbor(r->target);
    if (!e)
      e = &v6_new_neighbor(r->target, now);
    if (e->state == v6::nud::incomplete || e->state == v6::nud::unused ||
        e->mac != *r->opts.target_link_layer) {
      const bool was_incomplete = e->state == v6::nud::incomplete;
      e->mac = *r->opts.target_link_layer;
      e->state = v6::nud::stale;
      e->timer = time::instant::max();
      if (was_incomplete)
        v6_flush_pending(r->target, &e->mac);
    }
    if (r->target != r->destination)
      e->router = true;
  }
}

} // namespace vtr::net
