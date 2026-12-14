// The stack's protocol input above IPv4: ICMP (errors, rate limit, echo), path MTU
// discovery, IGMP queries and reports, UDP delivery, and TCP segments and resets (split
// from stack.cpp).
#include <cstring>
#include <vtr/net/detail/stack_internal.hpp>
#include <vtr/udp/udp.hpp>

namespace vtr::net {

using namespace detail;
using namespace internal;

bool stack::icmp_token(time::instant now) noexcept {
  const std::uint64_t cap = std::uint64_t{cfg_.icmp_error_burst} * 1000;
  if (now > icmp_refill_) {
    const auto ms = static_cast<std::uint64_t>((now - icmp_refill_).count_ms());
    if (ms > 0) {
      icmp_tokens_ = std::min(cap, icmp_tokens_ + ms * cfg_.icmp_errors_per_second);
      icmp_refill_ = icmp_refill_ + time::milliseconds(static_cast<std::int64_t>(ms));
    }
  }
  if (icmp_tokens_ < 1000)
    return false;
  icmp_tokens_ -= 1000;
  return true;
}

void stack::send_icmp_error(std::uint8_t type, std::uint8_t code, const ip::parsed& pk) noexcept {
  // RFC 1122 3.2.2: never about an ICMP error, a datagram to a broadcast or multicast
  // address, a non-initial fragment, or from a source that is not a unique host.
  if (!cfg_.ip.configured() || pk.h.destination != cfg_.ip.address || pk.h.fragment_offset != 0 ||
      pk.h.source.is_any() || pk.h.source.is_broadcast() || pk.h.source.is_multicast() ||
      pk.h.source == cfg_.ip.subnet_broadcast() || (pk.h.source.value >> 24) == 127)
    return;
  if (pk.h.protocol == ip::proto::icmp &&
      (pk.payload.empty() || ip::icmp::is_error(std::to_integer<std::uint8_t>(pk.payload[0]))))
    return;
  if (!icmp_token(clock_.now())) {
    ++stats_.icmp_errors_rate_limited;
    return;
  }
  const std::byte* start = pk.payload.data() - pk.h.header_length;
  const std::size_t orig =
      std::min<std::size_t>(pk.h.header_length + pk.payload.size(), ip::icmp::max_error_size);
  vtr::lease f = begin_ipv4(ip::icmp::header_size + orig);
  if (f.empty())
    return;
  auto out = f.append(static_cast<std::uint32_t>(ip::icmp::header_size + orig));
  std::memset(out.data(), 0, ip::icmp::header_size);
  out[0] = std::byte{type};
  out[1] = std::byte{code};
  std::memcpy(out.data() + ip::icmp::header_size, start, orig);
  store_be16(out.data() + 2, ip::checksum(out));
  ++stats_.icmp_errors_sent;
  finish_ipv4(f, ip::proto::icmp, cfg_.ip.address, pk.h.source, cfg_.ttl);
  send_ipv4(std::move(f), pk.h.source);
}

std::uint16_t stack::path_mtu(io::ipv4_address dst) const noexcept {
  for (const auto& p : path_mtus_)
    if (p.mtu != 0 && p.dst == dst)
      return std::min(p.mtu, caps_.mtu);
  return caps_.mtu;
}

void stack::lower_path_mtu(io::ipv4_address dst, std::uint16_t mtu, time::instant now) noexcept {
  // RFC 1191 allows 68; anything under 576 is clamped (RFC 8900 2.3: a forged small MTU
  // would otherwise force tiny segments; every IPv4 host takes 576, RFC 1122 3.3.3).
  constexpr std::uint16_t floor = 576;
  if (mtu < floor) {
    ++stats_.path_mtu_clamped;
    mtu = floor;
  }
  if (mtu >= path_mtu(dst) || path_mtus_.empty())
    return; // only ever lowered by an error (RFC 1191 6.1); it grows back by ageing
  ++stats_.path_mtu_lowered;
  path_mtu_entry* slot = nullptr;
  for (auto& p : path_mtus_)
    if (p.mtu != 0 && p.dst == dst)
      slot = &p;
  for (auto& p : path_mtus_)
    if (!slot && p.mtu == 0)
      slot = &p;
  io::ipv4_address evicted{};
  if (!slot) { // full: the estimate that would expire first goes
    slot = &path_mtus_[0];
    for (auto& p : path_mtus_)
      if (p.expires < slot->expires)
        slot = &p;
    evicted = slot->dst;
  }
  *slot = {dst, mtu, now + detail::path_mtu_age};
  if (!evicted.is_any())
    apply_path_mtu(evicted); // back to the interface MTU; an error lowers it again
  apply_path_mtu(dst);
  recompute_deadline();
}

void stack::apply_path_mtu(io::ipv4_address dst) noexcept {
  if (hooks_->tcp_path_mtu) // UDP reads the estimate when it sends
    hooks_->tcp_path_mtu(*this, dst);
}

void stack::hook_tcp_path_mtu(stack& s, io::ipv4_address dst) noexcept {
  for (auto& c : s.conns_) { // dst any(): every connection (the interface MTU changed)
    if (!c.in_use || c.v6 || (!dst.is_any() && c.remote.address() != dst))
      continue;
    // The interface MTU first (no floor: DHCP option 26 may set 68 to 575, review P9A-7),
    // then the path's (floored at 576 by lower_path_mtu, and at 536 bytes by TCP).
    c.c.set_link_mtu(s.caps_.mtu);
    c.c.set_path_mtu(s.path_mtu(c.remote.address()));
    s.flush_conn(c);
    s.after_change(c);
  }
}

void stack::expire_path_mtus(time::instant now) noexcept {
  for (auto& p : path_mtus_) {
    if (p.mtu == 0 || p.expires > now)
      continue;
    const io::ipv4_address dst = p.dst;
    p = {};
    ++stats_.path_mtu_expired;
    apply_path_mtu(dst);
  }
}

void stack::on_icmp_error(const ip::icmp::error_info& e) noexcept {
  ++stats_.icmp_errors_received;
  if (e.original_source != cfg_.ip.address || e.type == ip::icmp::source_quench ||
      e.type == ip::icmp::redirect) { // RFC 6633: ignore source quench; no routing table
    ++stats_.icmp_errors_ignored;
    return;
  }
  const std::uint16_t sport = load_be16(e.transport.data());
  const std::uint16_t dport = load_be16(e.transport.data() + 2);
  bool hard = false;
  io::error err = io::error::host_unreachable;
  if (e.type == ip::icmp::dest_unreachable) {
    switch (e.code) {
    case ip::icmp::net_unreachable:
      err = io::error::network_unreachable;
      break;
    case ip::icmp::protocol_unreachable:
    case ip::icmp::port_unreachable:
      err = io::error::connection_refused;
      hard = true;
      break;
    case ip::icmp::fragmentation_needed:
      err = io::error::message_too_long;
      break;
    default:
      break;
    }
  }
  // Path MTU discovery (RFC 1191): the next-hop MTU, or the plateau below the quoted
  // datagram's length when the router did not give one (or gave one the datagram fits).
  const bool frag_needed =
      e.type == ip::icmp::dest_unreachable && e.code == ip::icmp::fragmentation_needed;
  const std::uint16_t reported = e.next_hop_mtu != 0 && e.next_hop_mtu < e.quoted_length
                                     ? e.next_hop_mtu
                                     : ip::icmp::plateau_below(e.quoted_length);
  if (e.protocol == ip::proto::tcp) {
    if (hooks_->tcp_icmp_error &&
        hooks_->tcp_icmp_error(*this, e, err, hard, frag_needed, reported))
      return;
  } else if (e.protocol == ip::proto::udp) {
    if (udp_slot* up = find_udp(sport, {e.original_destination, dport})) {
      auto& u = *up;
      if (frag_needed)
        lower_path_mtu(e.original_destination, reported, clock_.now());
      u.error = {e.type,
                 e.code,
                 {e.original_destination, dport},
                 e.reporter,
                 frag_needed ? path_mtu(e.original_destination) : std::uint16_t{0}};
      u.has_error = true;
      // A connected socket hears its peer's refusal on its next receive or send, as a
      // connected kernel socket does; an unconnected one only through take_error, so a
      // forged error cannot reach a server's receive loop.
      if (hard && u.peer == io::ipv4_endpoint{e.original_destination, dport}) {
        u.refused = true;
        wake(u.reader);
      }
      return;
    }
  }
  ++stats_.icmp_errors_ignored;
}

bool stack::hook_tcp_icmp_error(stack& s, const ip::icmp::error_info& e, io::error err, bool hard,
                                bool frag_needed, std::uint16_t reported) noexcept {
  const std::uint16_t sport = load_be16(e.transport.data());
  const std::uint16_t dport = load_be16(e.transport.data() + 2);
  const io::ipv4_endpoint local{e.original_source, sport}, remote{e.original_destination, dport};
  conn_slot* c = s.find_conn(local, remote, true);
  if (!c)
    return false;
  const tcp::seq quoted{load_be32(e.transport.data() + 4)};
  if (frag_needed) {
    if (!c->c.in_flight(quoted)) {
      ++s.stats_.icmp_errors_ignored; // RFC 5927 4.1: forged, or about a stale segment
      return true;
    }
    s.lower_path_mtu(remote.address(), reported, s.clock_.now()); // flushes the connections
    return true;
  }
  if (!c->c.on_icmp_error(err, hard, quoted)) {
    ++s.stats_.icmp_errors_ignored; // RFC 5927: not in the send window
    return true;
  }
  s.flush_conn(*c);
  s.after_change(*c);
  return true;
}

void stack::on_icmp(const ip::parsed& pk) noexcept {
  const auto& d = pk.payload;
  // Echo requests to broadcast or multicast addresses are silently discarded (RFC 1122
  // 3.2.2.6 permits it; it avoids amplification). Errors arrive at our unicast address.
  if (d.size() < ip::icmp::header_size || pk.h.destination != cfg_.ip.address ||
      !cfg_.ip.configured() || ip::checksum(d) != 0)
    return;
  const auto type = std::to_integer<std::uint8_t>(d[0]);
  if (ip::icmp::is_error(type)) {
    if (auto e = ip::icmp::parse_error(d, pk.h.source))
      on_icmp_error(*e);
    else
      ++stats_.icmp_errors_ignored;
    return;
  }
  if (type == ip::icmp::echo_reply) { // to a waiting ping, if any (RFC 1122 3.2.2.6)
    echo_input(io::ipv6_address::mapped(pk.h.source), d);
    return;
  }
  if (type != ip::icmp::echo_request)
    return; // other informational messages: silently discarded (RFC 1122 3.2.2)
  ++stats_.icmp_echo;
  // A request reassembled from fragments may not fit the path: the reply, all its data
  // (RFC 1122 3.2.2.6), goes in fragments.
  const std::uint16_t mtu = path_mtu(pk.h.source);
  if (d.size() + ip::header_size > mtu) {
    std::byte head[ip::icmp::header_size];
    std::memcpy(head, d.data(), sizeof head);
    head[0] = std::byte{ip::icmp::echo_reply};
    store_be16(head + 2, 0);
    const auto body = d.subspan(sizeof head);
    store_be16(head + 2, ip::checksum_fold(ip::checksum_add(ip::checksum_add(0, head), body)));
    send_ipv4_fragments(ip::proto::icmp, pk.h.source, cfg_.ttl, 0, head, body, mtu);
    return;
  }
  const std::size_t n = d.size();
  vtr::lease f = begin_ipv4(n);
  if (f.empty())
    return;
  auto out = f.append(static_cast<std::uint32_t>(n));
  std::memcpy(out.data(), d.data(), n);
  out[0] = std::byte{ip::icmp::echo_reply};
  store_be16(out.data() + 2, 0);
  store_be16(out.data() + 2, ip::checksum(out));
  finish_ipv4(f, ip::proto::icmp, cfg_.ip.address, pk.h.source, cfg_.ttl);
  send_ipv4(std::move(f), pk.h.source);
}

void stack::on_igmp(const ip::parsed& pk) noexcept {
  const auto& d = pk.payload;
  // The checksum covers the whole IGMP message (RFC 2236 2.3).
  if (d.size() < ip::igmp::size || ip::checksum(d) != 0)
    return;
  const auto type = std::to_integer<std::uint8_t>(d[0]);
  const io::ipv4_address group{load_be32(d.data() + 4)};
  const time::instant now = clock_.now();
  if (type == ip::igmp::v1_report || type == ip::igmp::v2_report) {
    // Another member reported: cancel our pending report (RFC 2236 3, suppression).
    for (auto& g : groups_)
      if (!g.group.is_any() && g.group == group && pk.h.source != cfg_.ip.address) {
        g.report_at = time::instant::max();
        g.last_reporter = false;
      }
    return;
  }
  if (type != ip::igmp::membership_query)
    return;
  // Max Response Time in tenths of a second; 0 means an IGMPv1 query (RFC 2236 4).
  std::int64_t max_resp_us = std::int64_t{std::to_integer<std::uint8_t>(d[1])} * 100'000;
  if (max_resp_us == 0) {
    igmpv1_querier_until_ = now + igmpv1_router_timeout;
    max_resp_us = 10'000'000;
  }
  for (auto& g : groups_) {
    if (g.group.is_any() || g.group == all_systems || (!group.is_any() && group != g.group))
      continue;
    // Report after a random delay in (0, Max Response Time], keeping an earlier pending one.
    const time::instant at = now + time::microseconds(rng_.between(1, max_resp_us));
    if (at < g.report_at)
      g.report_at = at;
  }
  recompute_deadline();
}

void stack::on_udp(vtr::lease& frame, const ip::parsed& pk) noexcept {
  const bool verify = cfg_.verify_checksums && !caps_.rx_checksum_validated && !rx_l4_ok_;
  auto u = udp::parse(pk.payload, pk.h.source, pk.h.destination, verify);
  if (!u) {
    ++stats_.bad_udp;
    return;
  }
  if (udp_slot* sp = find_udp(u->h.destination_port, {pk.h.source, u->h.source_port})) {
    auto& s = *sp;
    if (s.count == udp_queue) {
      ++stats_.udp_queue_drops;
      return;
    }
    auto& q = s.queue[(s.head + s.count) % udp_queue];
    // Keep the received frame; trim its active region to the UDP payload.
    const auto start = static_cast<std::uint32_t>(u->payload.data() - frame.bytes().data());
    const auto len = static_cast<std::uint32_t>(u->payload.size());
    q.frame = std::move(frame);
    q.frame.trim_front(start);
    q.frame.trim_back(q.frame.size() - len);
    q.source = {pk.h.source, u->h.source_port};
    q.destination = pk.h.destination;
    q.v6 = false;
    ++s.count;
    wake(s.reader);
    return;
  }
  // No socket: port unreachable for unicast datagrams (RFC 1122 4.1.3.1); send_icmp_error
  // skips broadcast and multicast destinations. An ephemeral port of another core's share
  // (flow steering) may be open there: this host does not say it is unreachable.
  ++stats_.udp_no_port;
  if (other_share(u->h.destination_port))
    return;
  send_icmp_error(ip::icmp::dest_unreachable, ip::icmp::port_unreachable, pk);
}

void stack::send_reset(const ip::parsed& pk, const tcp::segment& s) noexcept {
  if (s.has(tcp::flag::rst) || pk.h.destination != cfg_.ip.address)
    return;
  tcp::segment r;
  r.source_port = s.destination_port;
  r.destination_port = s.source_port;
  if (s.has(tcp::flag::ack)) {
    r.sequence = s.acknowledgment;
    r.flags = tcp::flag::rst;
  } else {
    r.acknowledgment = s.sequence + s.length();
    r.flags = tcp::flag::rst | tcp::flag::ack;
  }
  vtr::lease f = begin_ipv4(tcp::header_size);
  if (f.empty())
    return;
  ++stats_.tcp_resets_sent;
  tcp::write(f.append(tcp::header_size), r, cfg_.ip.address, pk.h.source,
             caps_.tx_checksum_offload);
  finish_ipv4(f, ip::proto::tcp, cfg_.ip.address, pk.h.source, cfg_.ttl);
  send_ipv4(std::move(f), pk.h.source);
}

void stack::send_cookie(const ip::parsed& pk, const tcp::segment& syn, io::ipv4_endpoint local,
                        io::ipv4_endpoint remote) noexcept {
  const tcp::config tc = tcp_config_for(remote.address());
  const tcp::seq cookie = make_cookie(local, remote, syn.sequence, tcp::cookie_mss_index(syn));
  tcp::segment r = tcp::cookie_syn_ack(syn, cookie, tc, cfg_.tcp_rx_buffer, clock_.now(),
                                       make_ts_offset(local, remote));
  r.source_port = local.port();
  r.destination_port = remote.port();
  const auto n = static_cast<std::uint32_t>(tcp::header_length(r));
  vtr::lease f = begin_ipv4(n);
  if (f.empty())
    return;
  ++stats_.tcp_syn_cookies_sent;
  tcp::write(f.append(n), r, local.address(), remote.address(), caps_.tx_checksum_offload);
  finish_ipv4(f, ip::proto::tcp, local.address(), remote.address(), cfg_.ttl); // not ECT
  send_ipv4(std::move(f), pk.h.source);
}

bool stack::accept_cookie(const tcp::segment& ack, std::size_t li, io::ipv4_endpoint local,
                          io::ipv4_endpoint remote, time::instant now) noexcept {
  const auto mss_index = check_cookie(local, remote, ack.sequence - 1, ack.acknowledgment - 1);
  if (!mss_index)
    return false;
  auto& l = listeners_[li];
  if (l.count >= accept_backlog) // as a SYN would be: the client retransmits
    return true;
  auto idx = alloc_conn(true, remote.address());
  if (!idx)
    return true; // dropped: the cookie stays valid for the client's retransmission
  ++stats_.tcp_syn_cookies_accepted;
  auto& c = conns_[*idx];
  c.local = local;
  c.remote = remote;
  index_insert(c);
  c.listener = static_cast<std::int16_t>(li);
  c.c.set_path_mtu(path_mtu(remote.address()));
  c.c.open_from_cookie(tcp::cookie_syn(ack, *mss_index), ack, now, make_ts_offset(local, remote));
  flush_conn(c);
  after_change(c);
  return true;
}

void stack::on_tcp(const ip::parsed& pk) noexcept {
  if (pk.h.destination != cfg_.ip.address || !cfg_.ip.configured())
    return;
  const bool verify = cfg_.verify_checksums && !caps_.rx_checksum_validated && !rx_l4_ok_;
  auto s = tcp::parse(pk.payload, pk.h.source, pk.h.destination, verify);
  if (!s) {
    ++stats_.bad_tcp;
    return;
  }
#if VTR_TCP_ECN
  s->ecn = pk.h.tos & 3; // a router's congestion mark (RFC 3168 5)
#endif
  const io::ipv4_endpoint local{pk.h.destination, s->destination_port},
      remote{pk.h.source, s->source_port};
  const time::instant now = clock_.now();
  if (conn_slot* c = find_conn(local, remote)) {
    c->c.on_segment(*s, now);
    flush_conn(*c);
    after_change(*c);
    return;
  }
  // New connection?
  if (s->has(tcp::flag::syn) && !s->has(tcp::flag::ack) && !s->has(tcp::flag::rst)) {
    for (std::size_t li = 0; li < listeners_.size(); ++li) {
      auto& l = listeners_[li];
      if (!l.in_use || l.port != local.port())
        continue;
      // Accepted connections waiting in the backlog cap the listener. A half-open
      // connection may take any free slot; when none is left, alloc_conn reclaims a closed
      // one or evicts the oldest half-open one (decision 0022, RFC 4987 3.3 "oldest
      // drop"), or the SYN is dropped while connections are draining.
      if (l.count >= accept_backlog) {
        ++stats_.tcp_syn_dropped;
        return;
      }
      // With SYN cookies, a SYN that would evict or wait answers without state.
      auto idx = alloc_conn(true, remote.address(), !cfg_.syn_cookies);
      if (!idx && cfg_.syn_cookies) {
        send_cookie(pk, *s, local, remote);
        return;
      }
      if (!idx) {
        ++stats_.tcp_syn_dropped;
        return;
      }
      auto& c = conns_[*idx];
      c.local = local;
      c.remote = remote;
      index_insert(c);
      c.listener = static_cast<std::int16_t>(li);
      c.c.set_path_mtu(path_mtu(remote.address()));
      c.c.open_passive(*s, make_isn(local, remote), now, make_ts_offset(local, remote));
      flush_conn(c);
      after_change(c);
      return;
    }
  }
  // An ACK to a listener with no connection: perhaps the return of a SYN cookie.
  if (cfg_.syn_cookies && s->has(tcp::flag::ack) && !s->has(tcp::flag::syn) &&
      !s->has(tcp::flag::rst))
    for (std::size_t li = 0; li < listeners_.size(); ++li)
      if (listeners_[li].in_use && listeners_[li].port == local.port() &&
          accept_cookie(*s, li, local, remote, now))
        return;
  send_reset(pk, *s);
}

} // namespace vtr::net
