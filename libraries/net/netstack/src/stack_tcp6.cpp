// TCP over IPv6 (decision 0043): input, output, resets, the dual-stack handles. An IPv6
// connection is an ordinary slot flagged v6 whose addresses are its slot's extra bytes in
// its chunk (addrs6; the slot's endpoints keep the ports only); the tcp::connection is the
// same. Reached only through the IPv6 TCP hooks and the v6 handles, so a stack without IPv6
// (or without TCP) links none of it.
#include <cstring>
#include <new>
#include <vtr/net/detail/stack_internal.hpp>

namespace vtr::net {

using namespace detail;
using namespace internal;
namespace icmp6 = ip::icmp6;

namespace {
// The checksum over the IPv6 pseudo-header (RFC 8200 8.1), in place of the one tcp::write
// left (it writes the IPv4 form).
void seal_tcp6(std::span<std::byte> seg, const io::ipv6_address& src,
               const io::ipv6_address& dst) noexcept {
  store_be16(seg.data() + 16, 0);
  const auto c = ip::checksum_fold(
      ip::checksum_add(ip::v6::pseudo_header_sum(src, dst, ip::v6::next::tcp,
                                                 static_cast<std::uint32_t>(seg.size())),
                       seg));
  store_be16(seg.data() + 16, c);
}
} // namespace

void stack::hook_v6_tcp_input(stack& s, const ip::v6::parsed& pk,
                              std::span<const std::byte> seg) noexcept {
  s.on_tcp6(pk, seg);
}
void stack::hook_v6_tcp_flush(stack& s, conn_slot& c) noexcept { s.flush_conn6(c); }

tcp::config stack::tcp_config_for6(const io::ipv6_address& peer) noexcept {
  // As tcp_config_for: the MSS fits the link MTU (60 bytes of headers), and a scaled window
  // off the link needs timestamps.
  tcp::config tc = cfg_.tcp;
  tc.mss = std::min<std::uint16_t>(tc.mss, static_cast<std::uint16_t>(ipv6_link_mtu() - 60));
  const bool on_link = v6_next_hop(peer) == peer;
#if VTR_TCP_TIMESTAMPS
  tc.scaled_window_needs_timestamps = !on_link;
#else
  tc.window_scaling = tc.window_scaling && on_link;
#endif
  return tc;
}

std::uint64_t stack::isn_hash6(const io::ipv6_address& local, std::uint16_t lport,
                               const io::ipv6_address& remote, std::uint16_t rport) noexcept {
  std::byte m[36];
  std::memcpy(m, local.bytes.data(), 16);
  std::memcpy(m + 16, remote.bytes.data(), 16);
  store_be16(m + 32, lport);
  store_be16(m + 34, rport);
  return random::siphash24(isn_key_, m);
}

stack::conn_slot& stack::setup_conn6(std::uint32_t idx, const io::ipv6_address& local,
                                     std::uint16_t lport, const io::ipv6_address& remote,
                                     std::uint16_t rport) noexcept {
  auto& c = conns_[idx];
  c.v6 = true;
  c.local = {io::ipv4_address{}, lport};
  c.remote = {io::ipv4_address{}, rport};
  ::new (static_cast<void*>(conns_.extra(idx)))
      v6::conn_addrs{local, remote, flow_label6(local, remote, ip::v6::next::tcp, lport, rport)};
  index_insert_at(c, index_hash6(local, lport, remote, rport));
  // The connection budgets 40 bytes of headers against a path MTU; IPv6's are 20 more. A
  // Packet Too Big may already have lowered the estimate to this peer.
  c.c.set_path_mtu(static_cast<std::uint16_t>(v6_path_mtu(remote) - 20));
  return c;
}

v6::conn_addrs& stack::addrs6(const conn_slot& c) noexcept {
  return *std::launder(reinterpret_cast<v6::conn_addrs*>(conns_.extra(c.index)));
}

void stack::hook_v6_tcp_path_mtu(stack& s, const io::ipv6_address* dst) noexcept {
  for (auto& c : s.conns_) {
    if (!c.in_use || !c.v6 || (dst && s.addrs6(c).remote != *dst))
      continue;
    c.c.set_path_mtu(static_cast<std::uint16_t>(s.v6_path_mtu(s.addrs6(c).remote) - 20));
    s.flush_conn(c);
    s.after_change(c);
  }
}

void stack::hook_v6_tcp_address_removed(stack& s, const io::ipv6_address& a) noexcept {
  // RFC 4862 5.5.4: the address is invalid; its connections end without another segment
  // from it (flush_conn6 sends nothing from an address no longer ours, the reset either).
  for (auto& c : s.conns_) {
    if (!c.in_use || !c.v6 || c.c.finished() || s.addrs6(c).local != a)
      continue;
    c.c.abort();
    s.flush_conn(c);
    s.after_change(c);
  }
}

void stack::hook_v6_tcp_path_advice(stack& s, conn_slot& c, bool black_hole,
                                    time::instant now) noexcept {
  const io::ipv6_address remote = s.addrs6(c).remote;
  if (!black_hole) { // R1 (RFC 9293 MUST-20): neighbor unreachability detection checks the hop
    s.v6_reachability_hint(remote, false, now);
    return;
  }
  // A black hole: the estimate to the peer drops to the IPv6 minimum (every link carries
  // 1280 bytes, RFC 8200 5), for every connection to it; this one's segments follow it.
  s.v6_lower_path_mtu(remote, ip::v6::minimum_mtu, now);
  if (c.in_use)
    c.c.set_path_mtu(static_cast<std::uint16_t>(s.v6_path_mtu(remote) - 20));
}

// An ICMPv6 error quoting one of our segments (RFC 4443 3, RFC 5927): Packet Too Big
// lowers the path MTU if it quotes data in flight; port unreachable and an unrecognized
// next header are hard errors (as their IPv4 counterparts, RFC 1122 4.2.3.9); the rest
// soft. False when it names no connection.
bool stack::hook_v6_tcp_icmp_error(stack& s, const icmp6::error_info& e) noexcept {
  const std::uint16_t sport = load_be16(e.transport.data());
  const std::uint16_t dport = load_be16(e.transport.data() + 2);
  conn_slot* c = s.find_conn6(e.original_source, sport, e.original_destination, dport, true);
  if (!c)
    return false;
  const tcp::seq quoted{load_be32(e.transport.data() + 4)};
  if (e.type == icmp6::type::packet_too_big) {
    if (!c->c.in_flight(quoted)) {
      ++s.v6v().s->st.errors_ignored; // forged, or about a stale segment
      return true;
    }
    s.v6_lower_path_mtu(e.original_destination, e.mtu, s.clock_.now()); // flushes
    return true;
  }
  io::error err = io::error::host_unreachable;
  bool hard = false;
  if (e.type == icmp6::type::dest_unreachable) {
    if (e.code == icmp6::unreachable::no_route)
      err = io::error::network_unreachable;
    else if (e.code == icmp6::unreachable::port) {
      err = io::error::connection_refused;
      hard = true;
    }
  } else if (e.type == icmp6::type::parameter_problem &&
             e.code == ip::v6::param::unrecognized_next_header) {
    err = io::error::connection_refused;
    hard = true;
  }
  if (!c->c.on_icmp_error(err, hard, quoted)) {
    ++s.v6v().s->st.errors_ignored; // RFC 5927: not in the send window
    return true;
  }
  s.flush_conn(*c);
  s.after_change(*c);
  return true;
}

std::uint32_t stack::index_hash6(const io::ipv6_address& local, std::uint16_t lport,
                                 const io::ipv6_address& remote,
                                 std::uint16_t rport) const noexcept {
  std::uint64_t w[5];
  std::memcpy(w, local.bytes.data(), 16);
  std::memcpy(w + 2, remote.bytes.data(), 16);
  w[4] = std::uint64_t{lport} << 16 | rport;
  return static_cast<std::uint32_t>(random::siphash13_words(index_key_, w)); // as index_hash's
}

stack::conn_slot* stack::find_conn6(const io::ipv6_address& local, std::uint16_t lport,
                                    const io::ipv6_address& remote, std::uint16_t rport,
                                    bool finished_too) noexcept {
  // Through the 4-tuple index, as find_conn: per-packet work does not grow with the slots.
  // A finished connection still in its slot answers nothing (as find_conn): a segment for
  // its four-tuple is reset, a new SYN finds the listener (RFC 9293 3.10.7.1). Reached only
  // through the IPv6 TCP hooks: the index has buckets, and an indexed slot is in use.
  const std::uint32_t tag = index_hash6(local, lport, remote, rport);
  const std::size_t mask = conn_index_.size() - 1;
  for (std::size_t i = tag & mask; conn_index_[i].slot >= 0; i = (i + 1) & mask) {
    if (conn_index_[i].tag != tag)
      continue; // another four-tuple: its slot is not read
    auto& c = conns_[static_cast<std::uint32_t>(conn_index_[i].slot)];
    if (c.v6 && c.local.port() == lport && c.remote.port() == rport && addrs6(c).remote == remote &&
        addrs6(c).local == local && (finished_too || !c.c.finished()))
      return &c;
  }
  return nullptr;
}

// --- SYN cookies (RFC 4987 3.6) over IPv6: the layout of stack_tcp.cpp's -----------------------
tcp::seq stack::make_cookie6(const io::ipv6_address& local, std::uint16_t lport,
                             const io::ipv6_address& remote, std::uint16_t rport,
                             tcp::seq client_isn, std::uint8_t mss_index,
                             std::uint32_t period) noexcept {
  std::byte m[44];
  std::memcpy(m, local.bytes.data(), 16);
  std::memcpy(m + 16, remote.bytes.data(), 16);
  store_be16(m + 32, lport);
  store_be16(m + 34, rport);
  const std::uint64_t w = cookie_word(period, mss_index, client_isn.v);
  for (int i = 0; i < 8; ++i)
    m[36 + i] = static_cast<std::byte>(w >> (56 - 8 * i));
  return {cookie_value(period, mss_index, random::siphash24(cookie_key_, m))};
}

void stack::send_cookie6(const ip::v6::parsed& pk, const tcp::segment& syn) noexcept {
  const auto& local = pk.h.destination;
  const auto& remote = pk.h.source;
  const tcp::config tc = tcp_config_for6(remote);
  const auto period = static_cast<std::uint32_t>(clock_.now().ns / cookie_period_ns) & 31;
  const tcp::seq cookie = make_cookie6(local, syn.destination_port, remote, syn.source_port,
                                       syn.sequence, tcp::cookie_mss_index(syn), period);
  const std::uint64_t h = isn_hash6(local, syn.destination_port, remote, syn.source_port);
  tcp::segment r = tcp::cookie_syn_ack(syn, cookie, tc, cfg_.tcp_rx_buffer, clock_.now(),
                                       static_cast<std::uint32_t>(h >> 32));
  r.source_port = syn.destination_port;
  r.destination_port = syn.source_port;
  const auto n = static_cast<std::uint32_t>(tcp::header_length(r));
  vtr::lease f = begin_ipv6(n);
  if (f.empty())
    return;
  ++stats_.tcp_syn_cookies_sent;
  auto seg = f.append(n);
  tcp::write(seg, r, {}, {}, true);
  seal_tcp6(seg, local, remote);
  finish_ipv6(f, ip::v6::next::tcp, local, remote, v6v().s->hop_limit, 0, // not ECT
              flow_label6(local, remote, ip::v6::next::tcp, r.source_port, r.destination_port));
  (void)send_ipv6(std::move(f), remote);
}

bool stack::accept_cookie6(const ip::v6::parsed& pk, const tcp::segment& ack, std::size_t li,
                           time::instant now) noexcept {
  const auto& local = pk.h.destination;
  const auto& remote = pk.h.source;
  const tcp::seq cookie = ack.acknowledgment - 1;
  if (!cookie_fresh(cookie.v, clock_.now().ns))
    return false;
  const auto mss_index = static_cast<std::uint8_t>((cookie.v >> cookie_mss_shift) & 7);
  if (make_cookie6(local, ack.destination_port, remote, ack.source_port, ack.sequence - 1,
                   mss_index, cookie.v >> cookie_period_shift) != cookie)
    return false;
  auto& l = listeners_[li];
  // Dropped and counted as a SYN would be: the cookie stays valid for the client's
  // retransmission.
  if (l.count >= accept_backlog) {
    ++stats_.tcp_syn_dropped;
    return true;
  }
  auto idx = alloc_conn(true, tcp_config_for6(remote));
  if (!idx) {
    ++stats_.tcp_syn_dropped;
    return true;
  }
  ++stats_.tcp_syn_cookies_accepted;
  auto& c = setup_conn6(*idx, local, ack.destination_port, remote, ack.source_port);
  c.listener = static_cast<std::int32_t>(li);
  const std::uint64_t h = isn_hash6(local, ack.destination_port, remote, ack.source_port);
  c.c.open_from_cookie(tcp::cookie_syn(ack, mss_index), ack, now,
                       static_cast<std::uint32_t>(h >> 32));
  flush_conn(c);
  after_change(c);
  return true;
}

void stack::on_tcp6(const ip::v6::parsed& pk, std::span<const std::byte> seg) noexcept {
  if (pk.h.destination.is_multicast())
    return; // RFC 9293 MUST-57 (as for IPv4 broadcast)
  const bool verify = cfg_.verify_checksums && !caps_.rx_checksum_validated && !rx_l4_ok_;
  if (verify && ip::checksum_fold(ip::checksum_add(
                    ip::v6::pseudo_header_sum(pk.h.source, pk.h.destination, ip::v6::next::tcp,
                                              static_cast<std::uint32_t>(seg.size())),
                    seg)) != 0) {
    ++stats_.bad_tcp;
    return;
  }
  auto s = tcp::parse(seg, {}, {}, false);
  if (!s) {
    ++stats_.bad_tcp;
    return;
  }
#if VTR_TCP_ECN
  s->ecn = pk.h.traffic_class & 3;
#endif
  const time::instant now = clock_.now();
  if (conn_slot* c =
          find_conn6(pk.h.destination, s->destination_port, pk.h.source, s->source_port)) {
    const std::size_t unacked = c->c.unsent_or_unacked();
    c->c.on_segment(*s, now);
    // New data acknowledged: forward progress confirms the next hop reachable (RFC 4861
    // 7.3.1), sparing it a probe.
    if (c->c.unsent_or_unacked() < unacked)
      v6_reachability_hint(pk.h.source, true, now);
    flush_conn(*c);
    after_change(*c);
    return;
  }
  if (s->has(tcp::flag::syn) && !s->has(tcp::flag::ack) && !s->has(tcp::flag::rst)) {
    for (std::size_t li = 0; li < listeners_.size(); ++li) {
      auto& l = listeners_[li];
      if (!l.in_use || !l.v6 || l.port != s->destination_port)
        continue;
      if (l.count >= accept_backlog) {
        ++stats_.tcp_syn_dropped;
        return;
      }
      // With SYN cookies, a SYN that would evict or wait answers without state.
      auto idx = alloc_conn(true, tcp_config_for6(pk.h.source), !cfg_.syn_cookies);
      if (!idx && cfg_.syn_cookies) {
        send_cookie6(pk, *s);
        return;
      }
      if (!idx) {
        ++stats_.tcp_syn_dropped;
        return;
      }
      auto& c =
          setup_conn6(*idx, pk.h.destination, s->destination_port, pk.h.source, s->source_port);
      c.listener = static_cast<std::int32_t>(li);
      const std::uint64_t h =
          isn_hash6(pk.h.destination, s->destination_port, pk.h.source, s->source_port);
      c.c.open_passive(
          *s, {static_cast<std::uint32_t>(h) + static_cast<std::uint32_t>(clock_.now().ns / 4000)},
          now, static_cast<std::uint32_t>(h >> 32));
      flush_conn(c);
      after_change(c);
      return;
    }
  }
  // An ACK to a listener with no connection: perhaps the return of a SYN cookie.
  if (cfg_.syn_cookies && s->has(tcp::flag::ack) && !s->has(tcp::flag::syn) &&
      !s->has(tcp::flag::rst))
    for (std::size_t li = 0; li < listeners_.size(); ++li)
      if (listeners_[li].in_use && listeners_[li].v6 &&
          listeners_[li].port == s->destination_port && accept_cookie6(pk, *s, li, now))
        return;
  send_reset6(pk, *s);
}

void stack::send_reset6(const ip::v6::parsed& pk, const tcp::segment& s) noexcept {
  if (s.has(tcp::flag::rst) || !v6_accepts(pk.h.destination, false) ||
      pk.h.destination.is_multicast())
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
  vtr::lease f = begin_ipv6(tcp::header_size);
  if (f.empty())
    return;
  ++stats_.tcp_resets_sent;
  auto seg = f.append(tcp::header_size);
  tcp::write(seg, r, {}, {}, true);
  seal_tcp6(seg, pk.h.destination, pk.h.source);
  finish_ipv6(f, ip::v6::next::tcp, pk.h.destination, pk.h.source, v6v().s->hop_limit, 0,
              flow_label6(pk.h.destination, pk.h.source, ip::v6::next::tcp, r.source_port,
                          r.destination_port));
  (void)send_ipv6(std::move(f), pk.h.source);
}

// As flush_conn, over IPv6.
void stack::flush_conn6(conn_slot& c) noexcept {
  const time::instant now = clock_.now();
  const auto& a = addrs6(c);
  const std::uint8_t hops = c.ttl ? c.ttl : v6v().s->hop_limit;
  // RFC 4862 5.5.4: nothing goes from an address no longer ours (removed, or expired). The
  // connection ends; what it would send (a reset among it) is dropped.
  if (const v6::address_slot* own = v6_find_address(a.local); !own || !own->usable()) {
    if (!c.c.finished())
      c.c.abort();
    for (int i = 0; i < 8 && c.c.next_output(now, 0); ++i) {
    }
    schedule(c);
    next_deadline_ = std::min(next_deadline_, c.timer_at);
    return;
  }
  for (;;) {
    if (tx_retry_at_ != time::instant::max()) {
      mark_blocked(c);
      break;
    }
    // Several segments in one frame when the device cuts them and the next hop's link
    // address is known (such a frame cannot wait in the resolution queue).
    bool segmentable = false;
    if (caps_.tso_max_frame != 0 && tso_pool_ && !a.remote.is_multicast()) {
      const v6::neighbor* e = v6_neighbor(v6_next_hop(a.remote));
      segmentable = e && e->state != v6::nud::incomplete;
    }
    std::uint32_t burst = 0;
    vtr::lease f =
        new_tcp_frame(segmentable, ethernet::header_size + ip::v6::header_size + 60, burst);
    if (f.empty()) {
      block_output(c, now);
      break;
    }
    auto o = c.c.next_output(now, burst);
    if (!o)
      break;
    o->seg.source_port = c.local.port();
    o->seg.destination_port = c.remote.port();
    const std::size_t hl = tcp::header_length(o->seg);
    VTR_ASSERT(ethernet::header_size + ip::v6::header_size + hl + o->payload_length <=
               std::max<std::size_t>(max_frame, f.capacity()));
    f.clear(static_cast<std::uint32_t>(ethernet::header_size + ip::v6::header_size));
    auto seg = f.append(static_cast<std::uint32_t>(hl + o->payload_length));
    c.c.copy_payload(*o, seg.subspan(hl));
    tcp::write(seg, o->seg, {}, {}, true);
    if (o->segment_size != 0) // the device completes each piece's checksum
      store_be16(seg.data() + 16, ip::v6::partial_checksum(a.local, a.remote, ip::v6::next::tcp,
                                                           static_cast<std::uint32_t>(seg.size())));
    else
      seal_tcp6(seg, a.local, a.remote);
#if VTR_TCP_ECN
    const std::uint8_t ecn = o->seg.ecn;
#else
    const std::uint8_t ecn = 0;
#endif
    finish_ipv6(f, ip::v6::next::tcp, a.local, a.remote, hops, ecn, a.flow_label);
    if (!send_ipv6(std::move(f), a.remote, nullptr, o->segment_size)) {
      ++stats_.tcp_segments_refused;
      c.c.not_sent(*o);
      block_output(c, now);
      break;
    }
  }
  schedule(c);
  next_deadline_ = std::min({next_deadline_, c.timer_at, tx_retry_at_});
}

// --- handles ----------------------------------------------------------------------------------
tcp6_listener stack::tcp6_listen(std::uint16_t port) {
  if (!has_ipv6())
    vtr::raise<vtr::invalid_argument>(io::error::unsupported);
  auto listener = tcp_listen(port);
  listeners_[listener.index_].v6 = true;
  return tcp6_listener(std::move(listener));
}

stack::connect6_awaiter stack::tcp6_connect(io::ipv6_endpoint to, io::cancel_token t) noexcept {
  return {this, to, t};
}

io::ipv6_endpoint tcp6_stream::peer_endpoint() const noexcept {
  auto* c = s_.s_ ? s_.s_->conn(s_.id_) : nullptr;
  if (!c)
    return {};
  if (!c->v6)
    return io::ipv6_endpoint(c->remote);
  return {s_.s_->addrs6(*c).remote, c->remote.port()};
}

io::ipv6_endpoint tcp6_stream::local_endpoint() const noexcept {
  auto* c = s_.s_ ? s_.s_->conn(s_.id_) : nullptr;
  if (!c)
    return {};
  if (!c->v6)
    return io::ipv6_endpoint(c->local);
  return {s_.s_->addrs6(*c).local, c->local.port()};
}

stack::connect6_awaiter::~connect6_awaiter() {
  if (to_.is_v4())
    return; // v4_ cleans up after itself
  stack::unregister_waiter(w_);
  if (auto* c = s_->conn(id_); c && c->connecting) {
    c->connecting = false;
    if (!c->attached) {
      c->c.abort();
      s_->flush_conn(*c);
      s_->after_change(*c);
    }
  }
}

bool stack::connect6_awaiter::await_ready() noexcept {
  if (to_.is_v4())
    return v4_.await_ready();
  const io::ipv6_address dst = to_.address();
  if (!s_->has_ipv6()) {
    early_ = io::error::unsupported;
    return true;
  }
  if (dst.is_any() || dst.is_multicast() || to_.port() == 0) {
    early_ = io::error::invalid_argument;
    return true;
  }
  if (s_->v6_next_hop(dst).is_any()) {
    early_ = io::error::network_unreachable;
    return true;
  }
  // None while DAD runs, or (off the link) with only a link-local address so far.
  const io::ipv6_address src = s_->ipv6_source_for(dst);
  if (src.is_any()) {
    early_ = io::error::address_unavailable;
    return true;
  }
  auto idx = s_->alloc_conn(false, s_->tcp_config_for6(dst));
  // RFC 6056's F takes the remote address: its IPv6 one, folded to 32 bits.
  std::uint32_t folded = 0;
  for (int i = 0; i < 16; i += 4)
    folded ^= load_be32(reinterpret_cast<const std::byte*>(dst.bytes.data() + i));
  // Taken: a connection on the IPv6 four-tuple the port would make.
  struct tuple {
    io::ipv6_address src, dst;
    std::uint16_t dport;
  } const t{src, dst, to_.port()};
  const port_check taken = [](stack& s, std::uint16_t p, const void* ctx) noexcept {
    const auto& u = *static_cast<const tuple*>(ctx);
    return s.find_conn6(u.src, p, u.dst, u.dport, true) != nullptr;
  };
  const std::uint16_t port = s_->ephemeral_port({io::ipv4_address{folded}, to_.port()}, taken, &t);
  if (!idx || port == 0) {
    if (idx)
      s_->release_conn(s_->conns_[*idx]);
    early_ = io::error::no_buffer_space;
    return true;
  }
  auto& c = s_->setup_conn6(*idx, src, port, dst, to_.port());
  id_ = {*idx, s_->conns_.generation(*idx)};
  c.connecting = true;
  const std::uint64_t h = s_->isn_hash6(src, port, dst, to_.port());
  c.c.open_active({static_cast<std::uint32_t>(h) + static_cast<std::uint32_t>(s_->now().ns / 4000)},
                  s_->now(), static_cast<std::uint32_t>(h >> 32));
  started_ = true;
  s_->flush_conn(c);
  return c.c.established_once() || c.c.finished();
}

bool stack::connect6_awaiter::await_suspend(std::coroutine_handle<> h) noexcept {
  if (to_.is_v4())
    return v4_.await_suspend(h);
  return s_->register_waiter(w_, s_->conn(id_)->connector, h, t_);
}

io::outcome<tcp6_stream> stack::connect6_awaiter::await_resume() {
  if (to_.is_v4()) {
    auto r = v4_.await_resume(); // throws as it does
    if (!r)
      return std::unexpected(r.error());
    return tcp6_stream(std::move(*r));
  }
  // The outcome with every code, then the step that throws the failures (decision 0096).
  return io::raise_failures([&]() noexcept -> io::outcome<tcp6_stream> {
    if (!started_)
      return std::unexpected(early_);
    auto* c = s_->conn(id_);
    if (!c)
      return std::unexpected(io::error::connection_aborted);
    c->connecting = false;
    if (c->c.established_once() && !c->c.error()) {
      c->attached = true;
      s_->classify(*c); // as connect_awaiter's
      return tcp6_stream(tcp_stream(s_, id_));
    }
    if (!c->c.finished())
      c->c.abort();
    s_->flush_conn(*c);
    s_->after_change(*c);
    if (w_.canceled)
      return std::unexpected(io::error::canceled);
    return std::unexpected(c->c.error().value_or(io::error::connection_refused));
  }());
}

} // namespace vtr::net
