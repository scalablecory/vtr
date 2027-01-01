// The stack's IPv6 output path (decision 0043): building packets and flow labels (RFC
// 6437), ICMPv6 messages and errors (RFC 4443), the choice of next hop and the default
// router list (RFC 4861 6.3.6), fragmentation (RFC 8200 4.5) and sending through neighbor
// resolution (RFC 4861 7.2.2). Reached only through the IPv6 hooks, so a stack without IPv6
// links none of it.
#include <cstring>
#include <vtr/ip/icmp6.hpp>
#include <vtr/net/detail/stack_internal.hpp>

namespace vtr::net {

using namespace detail;
using namespace internal;
namespace icmp6 = ip::icmp6;

// --- output -----------------------------------------------------------------------------------
vtr::lease stack::begin_ipv6(std::size_t payload) noexcept {
  if (ethernet::header_size + ip::v6::header_size + payload > max_frame)
    return {};
  vtr::lease f = new_frame();
  if (f.empty())
    return f;
  f.clear(static_cast<std::uint32_t>(ethernet::header_size + ip::v6::header_size));
  return f;
}

void stack::finish_ipv6(vtr::lease& f, std::uint8_t next_header, const io::ipv6_address& src,
                        const io::ipv6_address& dst, std::uint8_t hop_limit,
                        std::uint8_t traffic_class, std::uint32_t flow_label) noexcept {
  ip::v6::header h;
  h.traffic_class = traffic_class;
  h.flow_label = flow_label;
  h.payload_length = static_cast<std::uint16_t>(f.size());
  h.next_header = next_header;
  h.hop_limit = hop_limit;
  h.source = src;
  h.destination = dst;
  ip::v6::write(f.prepend(ip::v6::header_size), h);
}

std::uint32_t stack::flow_label6(const io::ipv6_address& src, const io::ipv6_address& dst,
                                 std::uint8_t protocol, std::uint16_t sport,
                                 std::uint16_t dport) noexcept {
  // RFC 6437 appendix A: a hash of the 5-tuple under a secret key, so labels are uniform
  // over the 20 bits and an observer cannot predict another flow's (RFC 6437 6.1). Its
  // first nonzero 20 bits of the 64; 1 should all three be zero.
  std::byte m[37];
  std::memcpy(m, src.bytes.data(), 16);
  std::memcpy(m + 16, dst.bytes.data(), 16);
  m[32] = std::byte{protocol};
  store_be16(m + 33, sport);
  store_be16(m + 35, dport);
  std::uint64_t h = random::siphash24(v6v().s->flow_key, m);
  for (int i = 0; i < 3; ++i, h >>= 20)
    if (const auto label = static_cast<std::uint32_t>(h & 0xfffff); label != 0)
      return label;
  return 1;
}

void stack::send_icmp6(std::span<const std::byte> msg, const io::ipv6_address& src,
                       const io::ipv6_address& dst, std::uint8_t hop_limit, bool router_alert,
                       const io::mac_address* direct) noexcept {
  const std::size_t extra = router_alert ? ip::v6::router_alert_header_size : 0;
  vtr::lease f = begin_ipv6(extra + msg.size());
  if (f.empty())
    return;
  if (router_alert)
    ip::v6::write_router_alert_header(f.append(static_cast<std::uint32_t>(extra)),
                                      ip::v6::next::icmp6);
  auto out = f.append(static_cast<std::uint32_t>(msg.size()));
  std::memcpy(out.data(), msg.data(), msg.size());
  out[2] = out[3] = std::byte{0};
  icmp6::seal(src, dst, out);
  finish_ipv6(f, router_alert ? ip::v6::next::hop_by_hop : ip::v6::next::icmp6, src, dst,
              hop_limit);
  send_ipv6(std::move(f), dst, direct);
}

namespace {
// The ICMPv6 type of a packet's upper layer, found past any extension headers (a first
// fragment's included) without validating them; -1 when it is not ICMPv6, or cannot be
// told (a later fragment, a header that runs past the packet). RFC 4443 2.4 (e.1, e.2).
int quoted_icmp6_type(const ip::v6::parsed& pk) noexcept {
  std::uint8_t next = pk.h.next_header;
  std::size_t at = 0;
  const auto p = pk.payload;
  for (int hops = 0; hops < 16; ++hops) {
    switch (next) {
    case ip::v6::next::icmp6:
      return at < p.size() ? std::to_integer<int>(p[at]) : -1;
    case ip::v6::next::hop_by_hop:
    case ip::v6::next::routing:
    case ip::v6::next::destination:
      if (at + 2 > p.size())
        return -1;
      next = std::to_integer<std::uint8_t>(p[at]);
      at += (std::to_integer<std::size_t>(p[at + 1]) + 1) * 8;
      break;
    case ip::v6::next::fragment:
      if (at + 8 > p.size() || (load_be16(p.data() + at + 2) & 0xfff8) != 0)
        return -1; // a later fragment: its upper header is not in it
      next = std::to_integer<std::uint8_t>(p[at]);
      at += 8;
      break;
    default:
      return -1;
    }
  }
  return -1;
}
} // namespace

void stack::send_icmp6_error(std::uint8_t type, std::uint8_t code, std::uint32_t pointer,
                             const ip::v6::parsed& pk, bool even_multicast) noexcept {
  auto v = v6v();
  // RFC 4443 2.4 (e): not in answer to an error or a redirect, nor to a packet whose source
  // does not name one node, nor (but for the exceptions) to a multicast destination.
  if (pk.h.source.is_any() || pk.h.source.is_multicast() ||
      (pk.h.destination.is_multicast() && !even_multicast))
    return;
  if (const int t = quoted_icmp6_type(pk);
      t >= 0 && (icmp6::is_error(static_cast<std::uint8_t>(t)) || t == icmp6::type::redirect))
    return;
  // (f): rate limited, with the IPv4 errors' bucket.
  if (!icmp_token(clock_.now())) {
    ++v.s->st.errors_rate_limited;
    return;
  }
  const io::ipv6_address src =
      pk.h.destination.is_multicast() ? ipv6_source_for(pk.h.source) : pk.h.destination;
  if (src.is_any())
    return;
  // The offending packet from its IPv6 header, which sits just before the payload.
  const std::span<const std::byte> packet(pk.payload.data() - ip::v6::header_size,
                                          ip::v6::header_size + pk.payload.size());
  const std::size_t quote = std::min(packet.size(), icmp6::max_error_size);
  vtr::lease f = begin_ipv6(icmp6::header_size + quote);
  if (f.empty())
    return;
  auto out = f.append(static_cast<std::uint32_t>(icmp6::header_size + quote));
  (void)icmp6::write_error(out, type, code, pointer, packet);
  icmp6::seal(src, pk.h.source, out);
  finish_ipv6(f, ip::v6::next::icmp6, src, pk.h.source, v.s->hop_limit);
  ++v.s->st.errors_sent;
  (void)send_ipv6(std::move(f), pk.h.source);
}

bool stack::ipv6_on_link(const io::ipv6_address& a) noexcept {
  return has_ipv6() && !a.is_multicast() && !a.is_any() && v6_next_hop(a) == a;
}

io::ipv6_address stack::v6_next_hop(const io::ipv6_address& dst) noexcept {
  auto v = v6v();
  if (dst.is_link_local() || dst.is_multicast())
    return dst;
  for (const auto& d : v.destinations)
    if (!d.redirect.is_any() && d.dst == dst)
      return d.redirect;
  for (const auto& a : v.addresses) // our own prefixes are on the link (static addresses)
    if (a.usable() && !a.autoconfigured && !a.address.is_link_local() &&
        a.address.matches(dst, a.prefix_length))
      return dst;
  for (const auto& p : v.prefixes)
    if (p.length != 0 && dst.matches(p.prefix, p.length))
      return dst;
  // A default router: one known reachable first (RFC 4861 6.3.6); else round robin, from
  // the one after the last whose resolution failed (v6_router_failed).
  const v6::router* pick = nullptr;
  const std::size_t count = v.routers.size();
  for (std::size_t k = 0; k < count; ++k) {
    const v6::router& r = v.routers[(v.s->router_next + k) % count];
    if (r.ip.is_any())
      continue;
    const v6::neighbor* n = v6_neighbor(r.ip);
    if (n && n->state != v6::nud::incomplete) {
      pick = &r;
      break;
    }
    if (!pick)
      pick = &r;
  }
  return pick ? pick->ip : io::ipv6_address{}; // none: not on-link (RFC 4943)
}

void stack::v6_reachability_hint(const io::ipv6_address& dst, bool reachable,
                                 time::instant now) noexcept {
  v6::neighbor* e = v6_neighbor(v6_next_hop(dst));
  if (!e || e->state == v6::nud::incomplete)
    return;
  if (reachable) { // RFC 4861 7.3.1: an upper layer's confirmation (TCP forward progress)
    e->state = v6::nud::reachable;
    e->timer = after_ms(now, v6v().s->reachable_ms);
    e->probes = 0;
  } else if (e->state != v6::nud::probe) {
    // The upper layer suspects the path (RFC 9293 MUST-20): the hop is probed now, as
    // DELAY's end would (7.3.3), and removed if it does not answer.
    e->state = v6::nud::delay;
    e->timer = now;
  }
  note_deadline(e->timer);
}

void stack::v6_next_hop_gone(const io::ipv6_address& ip, bool router) noexcept {
  auto v = v6v();
  // RFC 4861 6.3.5: a router leaving the Default Router List takes the destinations sent
  // through it along: those redirected to it choose their next hop again (7.3.3 likewise
  // for a next hop found unreachable, `router` false: it stays in the list, 6.3.6). The
  // redirects it gave go too: they were its advice for destinations routed through it, and
  // nothing else would end them (decided by Claude under the delegation; 8.3 keeps them
  // no longer than the first hop that sent them).
  if (router)
    for (auto& r : v.routers)
      if (!r.ip.is_any() && r.ip == ip)
        r = {};
  for (auto& d : v.destinations)
    if (!d.redirect.is_any() && (d.redirect == ip || (router && d.redirected_by == ip))) {
      d.redirect = {};
      d.redirected_by = {};
    }
}

void stack::v6_router_failed(const io::ipv6_address& ip) noexcept {
  auto v = v6v();
  for (std::size_t i = 0; i < v.routers.size(); ++i)
    if (!v.routers[i].ip.is_any() && v.routers[i].ip == ip)
      v.s->router_next = static_cast<std::uint8_t>((i + 1) % v.routers.size());
}

bool stack::send_ipv6_fragments(std::uint8_t next_header, const io::ipv6_address& src,
                                const io::ipv6_address& dst, std::uint8_t hop_limit,
                                std::span<const std::byte> head, std::span<const std::byte> body,
                                std::uint16_t mtu, std::uint32_t flow_label) noexcept {
  auto v = v6v();
  const std::size_t total = head.size() + body.size();
  // Each fragment's data a multiple of 8 bytes but the last's.
  const std::size_t per =
      (std::size_t{mtu} - ip::v6::header_size - ip::v6::fragment_header_size) & ~std::size_t{7};
  const std::size_t pieces = (total + per - 1) / per;
  if (!has_room(pieces, &dst))
    return false;
  // To a next hop not yet resolved, each fragment waits in the queue as a packet of its own
  // (RFC 4861 7.2.2), where a newer one would push out an older: the datagram goes only if
  // every fragment finds a free place (a part of it could never be reassembled). Else
  // none goes and the caller hears so; resolution starts, for the next try.
  if (!dst.is_multicast()) {
    const io::ipv6_address hop = v6_next_hop(dst);
    const v6::neighbor* e = hop.is_any() ? nullptr : v6_neighbor(hop);
    if (!hop.is_any() && (!e || e->state == v6::nud::incomplete)) {
      std::size_t free = 0;
      for (const auto& p : v.pending)
        free += p.frame.empty() ? 1 : 0;
      if (pieces > free) {
        ++v.s->st.fragments_unqueued;
        if (!e) {
          v6_start_resolution(hop, clock_.now());
          send_ns(hop, io::ipv6_address::solicited_node(hop), false);
        }
        return false;
      }
    }
  }
  std::byte m[20];
  std::memcpy(m, dst.bytes.data(), 16);
  store_be32(m + 16, v.s->frag_id++);
  const auto id = static_cast<std::uint32_t>(random::siphash24(v.s->frag_key, m));
  ++v.s->st.datagrams_fragmented;
  for (std::size_t off = 0; off < total;) {
    const std::size_t n = std::min(per, total - off);
    vtr::lease f = begin_ipv6(ip::v6::fragment_header_size + n);
    if (f.empty()) {
      ++v.s->st.fragmentation_failures;
      return false;
    }
    auto out = f.append(static_cast<std::uint32_t>(ip::v6::fragment_header_size + n));
    ip::v6::write_fragment_header(out, next_header, static_cast<std::uint16_t>(off / 8),
                                  off + n < total, id);
    auto data = out.subspan(ip::v6::fragment_header_size);
    for (std::size_t i = 0; i < n;) { // [off, off + n) of head then body
      const std::size_t at = off + i;
      const auto from = at < head.size() ? head.subspan(at) : body.subspan(at - head.size());
      const std::size_t k = std::min(from.size(), n - i);
      std::memcpy(data.data() + i, from.data(), k);
      i += k;
    }
    finish_ipv6(f, ip::v6::next::fragment, src, dst, hop_limit, 0, flow_label);
    ++v.s->st.fragments_sent;
    if (told_no(send_ipv6(std::move(f), dst))) {
      ++v.s->st.fragmentation_failures;
      return false;
    }
    off += n;
  }
  return true;
}

void stack::v6_start_resolution(const io::ipv6_address& hop, time::instant now) noexcept {
  v6::neighbor& e = v6_new_neighbor(hop, now);
  e.state = v6::nud::incomplete;
  e.probes = 1; // the caller sends the first solicitation
  e.timer = after_ms(now, v6v().s->retrans_ms);
  note_deadline(e.timer);
}

handover stack::send_ipv6(vtr::lease f, const io::ipv6_address& dst, const io::mac_address* direct,
                          std::uint32_t segment_size) noexcept {
  auto v = v6v();
  auto eth = f.prepend(ethernet::header_size);
  ethernet::header h{{}, cfg_.mac, ethernet::type_ipv6};
  ++v.s->st.sent;
  if (dst.is_multicast() || direct) {
    h.destination = direct ? *direct : io::mac_address::for_ipv6_multicast(dst);
    ethernet::write(eth, h);
    return send_frame(std::move(f));
  }
  const io::ipv6_address hop = v6_next_hop(dst);
  if (hop.is_any()) {
    ++v.s->st.no_route;
    return handover::taken;
  }
  const time::instant now = clock_.now();
  v6::neighbor* e = v6_neighbor(hop);
  if (e && e->state != v6::nud::incomplete) {
    e->used = now;
    if (e->state == v6::nud::stale) { // 7.3.3: first use of a stale entry starts the delay
      e->state = v6::nud::delay;
      e->timer = now + v6::delay_first_probe;
      note_deadline(e->timer);
    }
    h.destination = e->mac;
    ethernet::write(eth, h);
    return send_frame(std::move(f), segment_size);
  }
  if (segment_size != 0) // too large to wait in the queue: the sender takes it back
    return handover::full;
  // Resolve: park the frame and solicit (7.2.2).
  // The entry first: making it may evict a resolving neighbor, freeing its frames. The
  // queue has a place per entry, so the frame always finds one.
  ethernet::write(eth, h);
  const bool solicit = !e;
  if (!e)
    v6_start_resolution(hop, now);
  if (v6::pending_frame* slot = v6_pending_slot(hop)) {
    slot->frame = std::move(f);
    slot->next_hop = hop;
    slot->seq = v.s->pending_seq++;
  } else {
    ++v.s->st.pending_dropped;
  }
  if (solicit) // after queueing: the solicitation takes the frame's source (v6_solicit_source)
    send_ns(hop, io::ipv6_address::solicited_node(hop), false);
  return handover::taken;
}

} // namespace vtr::net
