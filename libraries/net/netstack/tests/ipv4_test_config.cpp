// netstack_ipv4_test: configuration (TTL, Diffserv, table sizes, window scaling); RFC 791,
// 792 and 1122 rows; RFC 9293 3.9 rows (see ipv4_test.hpp).
#include "ipv4_test.hpp"

// --- configuration: TTL, Diffserv, table sizes, window scaling ---------------------------

namespace {
// A stack driven directly (no simulated link), configured with TTL 17 and DSCP AF11.
struct direct_stack {
  fixed_clock clock;
  fixed_buffer_pool<2048, 8> tx, rx;
  net::stack_config cfg = make_config();
  paged_buffer_pool<> tcp_rx{cfg.tcp_rx_buffer}, tcp_tx{cfg.tcp_tx_buffer};
  net::protocol_stack<> st{cfg, {}, time::clock_ref(clock), tx, {tcp_rx, tcp_tx}};
  capture_sink out;
  direct_stack() { st.attach(&capture_sink::transmit, &out, {}); }
  static net::stack_config make_config() {
    net::stack_config c{.secret = random::key{3, 4}};
    c.mac = io::mac_address{{0x02, 0, 0, 0, 0, 0x02}};
    c.ip = {addr(2), 24, {}};
    c.ttl = 17;
    c.tos = 0x28; // DSCP AF11
    return c;
  }
  void feed(const std::vector<std::byte>& f) {
    auto l = rx.try_acquire();
    std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    st.input(std::move(l), false);
  }
};
} // namespace

TEST_CASE("netstack-ipv4: TTL and Diffserv are configurable") {
  direct_stack d;
  d.feed(arp_reply_to(d.cfg.mac, addr(2)));
  d.feed(syn_frame(d.cfg.mac, addr(2), 4000, 1)); // to a closed port: answered with a RST
  REQUIRE(!d.out.frames.empty());
  const auto& rst = d.out.frames.back();
  REQUIRE(std::to_integer<int>(rst[23]) == ip::proto::tcp);
  CHECK_EQ(std::to_integer<int>(rst[14 + 1]), 0x28);
  CHECK_EQ(std::to_integer<int>(rst[14 + 8]), 17);
}

TEST_CASE("netstack-ipv4: a stack configured with TTL 0 is refused (RFC 1122 3.2.1.7)") {
  // MUST NOT send a datagram with TTL 0: before, such a configuration was taken and
  // every datagram left with it.
  const ::pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    fixed_clock clock;
    fixed_buffer_pool<2048, 8> tx;
    net::stack_config c = direct_stack::make_config();
    c.ttl = 0;
    paged_buffer_pool<> tcp_rx{c.tcp_rx_buffer}, tcp_tx{c.tcp_tx_buffer};
    net::protocol_stack<> st{c, {}, time::clock_ref(clock), tx, {tcp_rx, tcp_tx}};
    vtr::testing::exit_child(2); // constructed: not refused
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(WIFSIGNALED(status) ||
        (WIFEXITED(status) && WEXITSTATUS(status) != 2 && WEXITSTATUS(status) != 0));
}

TEST_CASE("netstack-ipv4: no TCP to broadcast or multicast addresses (RFC 1122 4.2.3.10)") {
  direct_stack d;
  for (io::ipv4_address bad : {io::ipv4_address::from_octets(224, 0, 0, 251),
                               io::ipv4_address::from_octets(255, 255, 255, 255),
                               io::ipv4_address::from_octets(10, 0, 0, 255)}) {
    auto a = d.st.tcp_connect({bad, 80});
    REQUIRE(a.await_ready()); // refused at once, thrown as the caller's mistake
    bool refused = false;
    try {
      (void)a.await_resume();
    } catch (const vtr::invalid_argument& f) {
      refused = f.code() == io::error::invalid_argument;
    }
    CHECK(refused);
  }
  CHECK_EQ(d.st.connections_in_use(), 0u);
  CHECK(d.out.frames.empty()); // nothing was sent
}

TEST_CASE("netstack-ipv4: three TCP timeouts resolve the next hop again (RFC 9293 MUST-20)") {
  sim_network n(23);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2))); // 10.0.0.99 is known, then goes silent
  advance(n, milliseconds(1));
  io::error result = io::error::io_failure;
  n.ex.spawn(connect_expect(h.net, {addr(99), 80}, &result));
  advance(n, milliseconds(6500)); // SYN timeouts at 1 s and 3 s: two retransmissions
  CHECK_EQ(peer.count(ethernet::type_arp), 0u);
  advance(n, milliseconds(1000)); // the third, at 7 s
  CHECK(peer.count(ethernet::type_arp) >= 1u);
  CHECK(peer.count(ethernet::type_ipv4, ip::proto::tcp) >= 4u); // still sending meanwhile
  advance(n, seconds(172)); // 3 minutes in: still trying (MUST-23)...
  CHECK(result == io::error::io_failure);
  advance(n, seconds(10)); // ...and given up after about 183 s
  CHECK(result == io::error::timed_out);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: a configured address is announced twice, 2 s apart (RFC 5227 2.3)") {
  sim_network n(24);
  auto& h = n.add_host(2, false);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  advance(n, milliseconds(1));
  h.net.configure({addr(2), 24, {}});
  auto announcements = [&] {
    std::size_t k = 0;
    for (auto& f : peer.captured) {
      if (f.size() < 42 || load_be16(f.data() + 12) != ethernet::type_arp)
        continue;
      auto a = ethernet::parse_arp(std::span(f).subspan(14));
      k += a && a->op == ethernet::arp_op::request && a->sender_ip == addr(2) &&
           a->target_ip == addr(2);
    }
    return k;
  };
  advance(n, milliseconds(1900));
  CHECK_EQ(announcements(), 1u);
  advance(n, milliseconds(200));
  CHECK_EQ(announcements(), 2u);
  advance(n, seconds(10));
  CHECK_EQ(announcements(), 2u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack: table sizes are the composition's choice") {
  // They were namespace constants (32 connections, 8 listeners, 16 UDP sockets) with 8-bit
  // slot numbers: no composition could have more than 127 connections or fewer tables.
  // Run-time values: the limits come from a variable, not the stack's type.
  volatile std::size_t connections = 200;
  const net::stack_limits limits{.connections = connections,
                                 .listeners = 1,
                                 .udp_sockets = 0,
                                 .arp_pending = 2,
                                 .reassembly = 0,
                                 .path_mtus = 0};
  fixed_clock clock;
  fixed_buffer_pool<2048, 16> tx, rx;
  net::stack_config cfg{.secret = random::key{5, 6}};
  cfg.mac = io::mac_address{{0x02, 0, 0, 0, 0, 0x02}};
  cfg.ip = {addr(2), 24, {}};
  cfg.tcp_rx_buffer = cfg.tcp_tx_buffer = 1024;
  paged_buffer_pool<> tcp_rx(cfg.tcp_rx_buffer), tcp_tx(cfg.tcp_tx_buffer);
  net::protocol_stack<net::stack_protocols{.reassembly = false}> st(
      cfg, limits, time::clock_ref(clock), tx, {tcp_rx, tcp_tx});
  CHECK_EQ(st.limits().connections, 200u);
  capture_sink out;
  st.attach(&capture_sink::transmit, &out, {});
  auto feed = [&](const std::vector<std::byte>& f) {
    auto l = rx.try_acquire();
    std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    st.input(std::move(l));
  };
  feed(arp_reply_to(cfg.mac, addr(2)));

  auto l = st.tcp_listen(80);
  bool full = false;
  try {
    (void)st.tcp_listen(81); // one listener
  } catch (const vtr::out_of_space& f) {
    full = f.code() == io::error::no_space;
  }
  CHECK(full);
  bool no_udp = false;
  try {
    (void)st.udp_bind(53); // no UDP sockets
  } catch (const vtr::out_of_space& f) {
    no_udp = f.code() == io::error::no_space;
  }
  CHECK(no_udp);

  for (std::uint16_t i = 0; i < 200; ++i)
    feed(syn_frame(cfg.mac, addr(2), static_cast<std::uint16_t>(4000 + i), 1000u * i));
  CHECK_EQ(st.connections_in_use(), 200u);
  CHECK_EQ(tcp_rx.stats().live_bytes, 200u * 1024); // a receive and a send buffer for each
  CHECK_EQ(tcp_tx.stats().live_bytes, 200u * 1024);
  // Every one is found again through the index (slot numbers past 127 included): a
  // repeated SYN is answered by its connection (an ACK of what it already received),
  // not given a new slot.
  for (std::uint16_t i : {std::uint16_t{199}, std::uint16_t{130}, std::uint16_t{0}}) {
    const std::size_t sent = out.frames.size();
    feed(syn_frame(cfg.mac, addr(2), static_cast<std::uint16_t>(4000 + i), 1000u * i));
    REQUIRE(out.frames.size() == sent + 1);
    const auto seg = tcp::parse(std::span(out.frames.back()).subspan(34), addr(2), addr(99), true);
    REQUIRE(seg.has_value());
    CHECK(seg->flags & tcp::flag::ack);
    CHECK(seg->acknowledgment == tcp::seq{1000u * i + 1});
    CHECK_EQ(seg->destination_port, 4000 + i);
  }
  CHECK_EQ(st.connections_in_use(), 200u);
}

namespace {
struct seen_datagram {
  std::uint8_t proto, ttl;
  io::ipv4_address dst;
  std::uint16_t dport;
};
// Records every IPv4 datagram host addr(1) sends (the segment is a hub).
task<void> record_ttls(sim::packet_port& p, std::vector<seen_datagram>* out, io::cancel_token t) {
  fixed_buffer_pool<2048, 4> pool;
  for (;;) {
    auto c = co_await p.receive(pool.try_acquire(), t);
    if (!c.status)
      co_return;
    auto f = c.buffer.bytes();
    if (f.size() < 38 || load_be16(f.data() + 12) != ethernet::type_ipv4 ||
        load_be32(f.data() + 26) != addr(1).value)
      continue;
    out->push_back({std::to_integer<std::uint8_t>(f[23]), std::to_integer<std::uint8_t>(f[22]),
                    io::ipv4_address{load_be32(f.data() + 30)}, load_be16(f.data() + 36)});
  }
}
task<void> ttl_scenario(sim_network& n, sim::packet_port& sniffer, std::vector<seen_datagram>* seen,
                        bool* ok) {
  io::cancel_source stop;
  n.ex.spawn(record_ttls(sniffer, seen, stop.token()));
  auto& a = n.hosts[0]->net; // 10.0.0.1
  auto& b = n.hosts[1]->net; // 10.0.0.2
  {
    auto u = a.udp_bind(0);
    co_await send_one(u, {addr(2), 1001}); // default: 64
    u.set_ttl(7);
    co_await send_one(u, {addr(2), 1002});                                     // 7
    co_await send_one(u, {io::ipv4_address::from_octets(224, 0, 0, 9), 1003}); // 7 as well
    u.set_ttl(0);
    co_await send_one(u, {io::ipv4_address::from_octets(224, 0, 0, 9), 1004}); // 1 again
  }
  {
    auto u = a.udp_bind(0); // the slot's setting does not outlive its socket
    co_await send_one(u, {addr(2), 1005});
  }
  auto l = b.tcp_listen(80);
  net::tcp_stream client, server;
  co_await when_all(accept_into(l, &server), connect_into(a, {addr(2), 80}, &client));
  client.set_ttl(9);
  std::size_t got = 0;
  co_await when_all(write_bytes(client, 3000), read_bytes(server, 3000, &got));
  *ok = got == 3000;
  co_await n.ex.sleep_for(milliseconds(10));
  stop.request_cancel();
  co_await n.ex.sleep_for(milliseconds(1));
}
} // namespace

namespace {
// Destination and window-scale option of each SYN host addr(1) sends.
struct seen_syn {
  io::ipv4_address dst;
  bool wscale, ts;
};
task<void> record_syns(sim::packet_port& p, std::vector<seen_syn>* out, io::cancel_token t) {
  fixed_buffer_pool<2048, 4> pool;
  for (;;) {
    auto c = co_await p.receive(pool.try_acquire(), t);
    if (!c.status)
      co_return;
    auto f = c.buffer.bytes();
    if (f.size() < 54 || load_be16(f.data() + 12) != ethernet::type_ipv4 ||
        std::to_integer<int>(f[23]) != ip::proto::tcp ||
        load_be32(f.data() + 26) != addr(1).value || (std::to_integer<int>(f[47]) & 0x02) == 0)
      continue;
    const std::size_t end = 34 + 4 * (std::to_integer<std::size_t>(f[46]) >> 4);
    bool ws = false, ts = false;
    for (std::size_t i = 54; i < end && i < f.size();) {
      const int kind = std::to_integer<int>(f[i]);
      if (kind == 0)
        break;
      if (kind == 1) {
        ++i;
        continue;
      }
      ws |= kind == 3;
      ts |= kind == 8;
      i += std::max<std::size_t>(2, std::to_integer<std::size_t>(f[i + 1]));
    }
    out->push_back({io::ipv4_address{load_be32(f.data() + 30)}, ws, ts});
  }
}
task<void> scale_scenario(sim_network& n, sim::packet_port& sniffer, std::vector<seen_syn>* seen,
                          bool* ok) {
  io::cancel_source stop;
  n.ex.spawn(record_syns(sniffer, seen, stop.token()));
  auto l_far = n.hosts[1]->net.tcp_listen(80);
  auto l_near = n.hosts[2]->net.tcp_listen(80);
  net::tcp_stream c1, s1, c2, s2;
  co_await when_all(accept_into(l_near, &s1), connect_into(n.hosts[0]->net, {addr(3), 80}, &c1));
  co_await when_all(accept_into(l_far, &s2), connect_into(n.hosts[0]->net, {far(2), 80}, &c2));
  *ok = c1.valid() && s1.valid() && c2.valid() && s2.valid();
#if VTR_TCP_TIMESTAMPS
  // Both ends negotiate timestamps, so the off-link pair may use a scaled window.
  if (const auto* sc = n.hosts[1]->net.connection_for(s2))
    *ok = *ok && sc->timestamps_on();
  if (const auto* cc = n.hosts[0]->net.connection_for(c2))
    *ok = *ok && cc->timestamps_on();
#else
  // The off-link passive side does not scale either (it would not see the option).
  if (const auto* sc = n.hosts[1]->net.connection_for(s2))
    *ok = *ok && sc->receive_shift() == 0;
#endif
  stop.request_cancel();
  co_await n.ex.sleep_for(milliseconds(1));
}
} // namespace

TEST_CASE("netstack: off the local link, window scaling comes with timestamps (PAWS)") {
  // Without timestamps and PAWS, a scaled window lets the sequence space wrap within a
  // segment lifetime at the measured rates; off the local link that admits old duplicates.
  // With timestamps built in (decision 0042), scaling and timestamps are offered to every
  // peer, and a window above 64 KiB is used off-link only once timestamps are on (the cap
  // itself: tcp_test "a window above 64 KiB off-link needs timestamps"); without them,
  // scaling is offered on-link only.
  sim_network n(1);
  add_routed_hosts(n);
  n.add_host(3, ip::interface_config{addr(3), 24, addr(254)});
  router r(n, 1500, true);
  sim::packet_port sniffer(n.seg, io::mac_address{{0x02, 0, 0, 0, 0, 0x99}});
  std::vector<seen_syn> seen;
  bool ok = false;
  REQUIRE(n.run(scale_scenario(n, sniffer, &seen, &ok), seconds(30)));
  CHECK(ok);
  bool near_ws = false, far_syn = false, far_ws = false, far_ts = false;
  for (const auto& s : seen) {
    if (s.dst == addr(3))
      near_ws |= s.wscale;
    if (s.dst == far(2)) {
      far_syn = true;
      far_ws |= s.wscale;
      far_ts |= s.ts;
    }
  }
  CHECK(near_ws); // on-link: offered
  CHECK(far_syn);
  CHECK(far_ws == tcp::has_timestamps); // through the router: only with timestamps
  CHECK(far_ts == tcp::has_timestamps);
}

#if VTR_TCP_ECN
TEST_CASE("netstack-ipv4: TCP data is ECN-capable, and a router's CE marks slow the sender "
          "without loss (RFC 3168)") {
  for (int requested = 0; requested < 2; ++requested) {
    sim_network n(5);
    n.tcp_config.ecn = requested ? tcp::config::ecn_use::request : tcp::config::ecn_use::accept;
    add_routed_hosts(n);
    router r(n, 1500, true);
    r.mark_every = 10;
    auto& a = n.hosts[0]->net;
    net::tcp_stream client, server;
    REQUIRE(n.run(open_pair(n, &client, &server), seconds(5)));
    std::size_t got = 0;
    REQUIRE(n.run(push(client, server, 200000, &got), seconds(30)));
    CHECK_EQ(got, 200000u);
    const tcp::connection* k = a.connection_for(client);
    REQUIRE(k != nullptr);
    if (requested) {
      // Data segments carry ECT(0) in the IP header; the CE the router set reaches the
      // receiver, comes back as ECE, and the sender cuts its window, nothing lost.
      CHECK(k->ecn_on());
      CHECK(r.ect_seen >= 100u);
      CHECK(r.marked >= 10u);
      CHECK(k->stats().ecn_reductions >= 1u);
      CHECK_EQ(k->stats().fast_retransmits, 0u);
      CHECK_EQ(k->stats().timeouts, 0u);
      const tcp::connection* srv = n.hosts[1]->net.connection_for(server);
      REQUIRE(srv != nullptr);
      CHECK_EQ(srv->stats().ecn_ce_received, r.marked);
    } else {
      // Neither side asks (the default): nothing is ECN-capable.
      CHECK(!k->ecn_on());
      CHECK_EQ(r.ect_seen, 0u);
      CHECK(r.not_ect_tcp > 100u);
    }
  }
}
#endif

TEST_CASE("netstack: sockets and connections can set their own IP TTL") {
  // Every datagram had stack_config::ttl (multicast a fixed default): an mDNS unicast
  // reply could not carry the 255 RFC 6762 11 asks for. Multicast defaults to TTL 1
  // (RFC 1112 6.1); before 2026-12-08 it was 255, a deviation.
  sim_network n(1);
  n.add_host(1);
  n.add_host(2);
  sim::packet_port sniffer(n.seg, io::mac_address{{0x02, 0, 0, 0, 0, 0x99}});
  std::vector<seen_datagram> seen;
  bool ok = false;
  REQUIRE(n.run(ttl_scenario(n, sniffer, &seen, &ok), seconds(30)));
  CHECK(ok);
  auto udp_ttl = [&](std::uint16_t port) {
    for (const auto& d : seen)
      if (d.proto == ip::proto::udp && d.dport == port)
        return int{d.ttl};
    return -1;
  };
  CHECK_EQ(udp_ttl(1001), 64);
  CHECK_EQ(udp_ttl(1002), 7);
  CHECK_EQ(udp_ttl(1003), 7);
  CHECK_EQ(udp_ttl(1004), 1);
  CHECK_EQ(udp_ttl(1005), 64);
  unsigned tcp9 = 0, tcp_other = 0;
  for (const auto& d : seen)
    if (d.proto == ip::proto::tcp)
      ++(d.ttl == 9 ? tcp9 : tcp_other);
  CHECK(tcp9 >= 3u);      // the data segments after set_ttl
  CHECK(tcp_other >= 1u); // the SYN went out before it, with 64
}

TEST_CASE("netstack-ipv4: an ARP request the stack sends is padded to 60 octets (IEEE 802.3)") {
  sim_network n(21);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  fixed_buffer_pool<2048, 4> pool;
  auto s = h.net.udp_bind(4000);
  n.ex.spawn(send_to_closed(s, pool, {addr(99), 9}));
  REQUIRE(n.run_until([&] { return peer.count(ethernet::type_arp) > 0; }, seconds(1)));
  for (const auto& f : peer.captured)
    if (load_be16(f.data() + 12) == ethernet::type_arp)
      CHECK_EQ(f.size(), 60u); // 14 + 28 would be 42: below the minimum
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

// --- RFC 791, 792 and 1122 rows: ICMP received, TTL, identification ----------------------

namespace {
// The host's socket on port 4000 sends one datagram to 10.0.0.99:9 (resolved); the peer
// answers with an ICMP message of `type` and `code` quoting it. Returns the socket's error.
struct icmp_case {
  sim_network n{24};
  net::testing::sim_host& h = n.add_host(2);
  raw_peer peer{n.seg};
  fixed_buffer_pool<2048, 4> pool;
  std::optional<net::udp_socket> s;
  icmp_case() {
    n.ex.spawn(capture(peer));
    peer.send(arp_reply_to(h.port.mac(), addr(2)));
    advance(n, milliseconds(1));
    s.emplace(h.net.udp_bind(4000));
    n.ex.spawn(send_to_closed(*s, pool, {addr(99), 9}));
    REQUIRE(n.run_until([&] { return peer.count(ethernet::type_ipv4, ip::proto::udp) == 1; },
                        seconds(1)));
  }
  ~icmp_case() {
    peer.stop.request_cancel();
    advance(n, milliseconds(1));
  }
  void answer(std::uint8_t type, std::uint8_t code) {
    std::vector<std::byte> sent;
    for (auto& f : peer.captured)
      if (f.size() >= 42 && load_be16(f.data() + 12) == ethernet::type_ipv4)
        sent = f;
    std::vector<std::byte> body(8 + 28);
    body[0] = std::byte{type};
    body[1] = std::byte{code};
    std::memcpy(body.data() + 8, sent.data() + 14, 28);
    store_be16(body.data() + 2, ip::checksum(body));
    peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, body));
    advance(n, milliseconds(10));
  }
};
} // namespace

TEST_CASE(
    "netstack-ipv4: a received parameter problem reaches the socket as a soft error (RFC 792)") {
  icmp_case c;
  c.answer(ip::icmp::parameter_problem, 0);
  auto e = c.s->take_error();
  REQUIRE(e.has_value());
  CHECK_EQ(e->type, ip::icmp::parameter_problem);
  CHECK_EQ(c.h.net.stats().icmp_errors_received, 1u);
}

TEST_CASE("netstack-ipv4: a received time exceeded reaches the socket (RFC 1122 3.2.2.4)") {
  icmp_case c;
  c.answer(ip::icmp::time_exceeded, 0);
  auto e = c.s->take_error();
  REQUIRE(e.has_value());
  CHECK_EQ(e->type, ip::icmp::time_exceeded);
}

TEST_CASE("netstack-ipv4: a received source quench is ignored (RFC 6633)") {
  icmp_case c;
  c.answer(ip::icmp::source_quench, 0);
  CHECK(!c.s->take_error().has_value());
}

TEST_CASE("netstack-ipv4: timestamp and information requests get no reply (RFC 792)") {
  sim_network n(25);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  for (std::uint8_t type : {std::uint8_t{13}, std::uint8_t{15}, std::uint8_t{8}}) {
    std::vector<std::byte> body(20);
    body[0] = std::byte{type};
    store_be16(body.data() + 2, ip::checksum(body));
    peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, body));
    advance(n, milliseconds(10));
  }
  CHECK_EQ(peer.count(ethernet::type_ipv4, ip::proto::icmp, ip::icmp::echo_reply), 1u);
  CHECK_EQ(peer.count(ethernet::type_ipv4, ip::proto::icmp), 1u); // the echo's reply only
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: an unconfigured stack takes unicast UDP to port 68 (RFC 2131 4.1)") {
  // A server may unicast the OFFER to chaddr and yiaddr before the client has an address.
  sim_network n(31);
  auto& h = n.add_host(2, false);
  REQUIRE(!h.net.interface().configured());
  fixed_buffer_pool<2048, 4> rx;
  auto sock = h.net.udp_bind(68);
  std::vector<std::byte> got;
  n.ex.spawn(receive_one(sock, rx, &got));
  raw_peer peer(n.seg);
  const auto offered = io::ipv4_address::from_octets(10, 0, 0, 50);
  peer.send(ipv4_frame(h.port.mac(), offered, ip::proto::udp, udp_datagram(offered, 68, 12, 4)));
  REQUIRE(n.run_until([&] { return !got.empty(); }, seconds(1)));
  CHECK_EQ(got.size(), 12u);
}

TEST_CASE("netstack-ipv4: a datagram that arrives with TTL 1 is delivered (RFC 791 3.1)") {
  // A host neither decrements nor checks the TTL of what it receives; only a router does.
  sim_network n(23);
  auto& h = n.add_host(2);
  fixed_buffer_pool<2048, 4> rx;
  auto sock = h.net.udp_bind(5000);
  std::vector<std::byte> got;
  n.ex.spawn(receive_one(sock, rx, &got));
  raw_peer peer(n.seg);
  const auto dgram = udp_datagram(addr(2), 5000, 10, 3);
  auto f = ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, dgram);
  f[14 + 8] = std::byte{1};
  store_be16(f.data() + 14 + 10, 0);
  store_be16(f.data() + 14 + 10, ip::checksum(std::span(f).subspan(14, 20)));
  peer.send(f);
  REQUIRE(n.run_until([&] { return !got.empty(); }, seconds(1)));
  CHECK_EQ(got.size(), 10u);
}

TEST_CASE("netstack-ipv4: each datagram sent has its own identification (RFC 791 3.1)") {
  sim_network n(22);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2))); // 10.0.0.99 is resolved
  advance(n, milliseconds(1));
  fixed_buffer_pool<2048, 16> pool;
  auto s = h.net.udp_bind(4000);
  for (int i = 0; i < 8; ++i)
    n.ex.spawn(send_to_closed(s, pool, {addr(99), 9}));
  REQUIRE(n.run_until([&] { return peer.count(ethernet::type_ipv4, ip::proto::udp) == 8; },
                      seconds(1)));
  std::vector<std::uint16_t> ids;
  for (const auto& f : peer.captured)
    if (load_be16(f.data() + 12) == ethernet::type_ipv4)
      ids.push_back(load_be16(f.data() + 18));
  std::sort(ids.begin(), ids.end());
  CHECK(std::adjacent_find(ids.begin(), ids.end()) == ids.end());
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

// --- RFC 9293 3.9 rows: source quench, broadcast SYNs, listeners -------------------------

namespace {
// An ICMP message of `type`/`code` from 10.0.0.99 quoting the first 28 bytes of the IP
// datagram in `frame` (a frame the host sent), with the TCP sequence replaced by `seq`.
std::vector<std::byte> icmp_quoting(const std::vector<std::byte>& frame, io::mac_address to_mac,
                                    io::ipv4_address to, std::uint8_t type, std::uint8_t code,
                                    std::uint32_t seq) {
  std::vector<std::byte> body(8 + 28);
  body[0] = std::byte{type};
  body[1] = std::byte{code};
  std::memcpy(body.data() + 8, frame.data() + 14, 28);
  store_be32(body.data() + 8 + 20 + 4, seq);
  store_be16(body.data() + 2, ip::checksum(body));
  return ipv4_frame(to_mac, to, ip::proto::icmp, body);
}
// The host connects to 10.0.0.99:80 (which never answers); returns the SYN it sent.
std::vector<std::byte> start_connect(sim_network& n, net::testing::sim_host& h, raw_peer& peer,
                                     io::error* result) {
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  n.ex.spawn(connect_expect(h.net, {addr(99), 80}, result));
  VTR_ASSERT(n.run_until([&] { return peer.count(ethernet::type_ipv4, ip::proto::tcp) >= 1; },
                         seconds(1)));
  for (auto& f : peer.captured)
    if (f.size() >= 54 && load_be16(f.data() + 12) == ethernet::type_ipv4 &&
        std::to_integer<std::uint8_t>(f[23]) == ip::proto::tcp)
      return f;
  return {};
}
} // namespace

TEST_CASE(
    "netstack-ipv4: net, host and source-route unreachable never abort TCP (RFC 9293 3.9.2)") {
  sim_network n(26);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  io::error result = io::error::io_failure; // "still connecting"
  const auto syn = start_connect(n, h, peer, &result);
  REQUIRE(!syn.empty());
  const std::uint32_t iss = load_be32(syn.data() + 34 + 4);
  for (std::uint8_t code :
       {ip::icmp::net_unreachable, ip::icmp::host_unreachable, ip::icmp::source_route_failed}) {
    peer.send(icmp_quoting(syn, h.port.mac(), addr(2), ip::icmp::dest_unreachable, code, iss));
    advance(n, milliseconds(10));
  }
  CHECK_EQ(h.net.stats().icmp_errors_received, 3u);
  CHECK_EQ(result, io::error::io_failure); // soft errors: still connecting
  // Port unreachable is hard in SYN-SENT: the connect ends (and its coroutine with it).
  peer.send(icmp_quoting(syn, h.port.mac(), addr(2), ip::icmp::dest_unreachable,
                         ip::icmp::port_unreachable, iss));
  REQUIRE(n.run_until([&] { return result != io::error::io_failure; }, seconds(1)));
  CHECK_EQ(result, io::error::connection_refused);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: a source quench for a TCP connection is discarded (RFC 9293 3.9.2)") {
  sim_network n(27);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  io::error result = io::error::io_failure;
  const auto syn = start_connect(n, h, peer, &result);
  REQUIRE(!syn.empty());
  const std::uint32_t iss = load_be32(syn.data() + 34 + 4);
  CHECK_EQ(load_be32(syn.data() + 14 + 12), addr(2).value); // the SYN's source: the stack's
  const auto syns = peer.count(ethernet::type_ipv4, ip::proto::tcp);
  peer.send(icmp_quoting(syn, h.port.mac(), addr(2), ip::icmp::source_quench, 0, iss));
  advance(n, milliseconds(10));
  CHECK_EQ(result, io::error::io_failure);
  // Before the first retransmission (1 s) nothing else is sent: no slowing, no reaction.
  CHECK_EQ(peer.count(ethernet::type_ipv4, ip::proto::tcp), syns);
  peer.send(icmp_quoting(syn, h.port.mac(), addr(2), ip::icmp::dest_unreachable,
                         ip::icmp::port_unreachable, iss)); // ends the connect
  REQUIRE(n.run_until([&] { return result != io::error::io_failure; }, seconds(1)));
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: a SYN to a broadcast or multicast address is dropped (RFC 9293 3.9.1)") {
  sim_network n(29);
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  for (const io::ipv4_address to :
       {io::ipv4_address::broadcast(), io::ipv4_address::from_octets(10, 0, 0, 255),
        io::ipv4_address::from_octets(224, 0, 0, 1)}) {
    peer.send(syn_frame(io::mac_address::broadcast(), to, 4000, 1));
    advance(n, milliseconds(10));
  }
  CHECK_EQ(peer.count(ethernet::type_ipv4, ip::proto::tcp), 0u); // no SYN-ACK, no RST
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: one listener's connections do not reach another (RFC 9293 3.9.1)") {
  sim_network n(30);
  auto& a = n.add_host(1);
  auto& b = n.add_host(2);
  auto l80 = b.net.tcp_listen(80);
  auto l81 = b.net.tcp_listen(81);
  net::tcp_stream s80, s81, c;
  n.ex.spawn(accept_into(l80, &s80));
  n.ex.spawn(accept_into(l81, &s81));
  n.ex.spawn(connect_into(a.net, {addr(2), 81}, &c));
  REQUIRE(n.run_until([&] { return s81.valid() && c.valid(); }, seconds(2)));
  advance(n, milliseconds(100));
  CHECK(!s80.valid()); // the other listener still waits
  l80.close();
}

TEST_CASE("netstack-ipv4: a SYN from a broadcast source address is dropped (RFC 9293 3.9.1)") {
  sim_network n(28);
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  const io::ipv4_address bcast = io::ipv4_address::broadcast();
  tcp::segment s;
  s.source_port = 4000;
  s.destination_port = 80;
  s.sequence = tcp::seq{1};
  s.flags = tcp::flag::syn;
  s.window = 8192;
  std::vector<std::byte> seg(tcp::header_length(s));
  tcp::write(seg, s, bcast, addr(2));
  auto f = ipv4_frame(h.port.mac(), addr(2), ip::proto::tcp, seg);
  store_be32(f.data() + 14 + 12, bcast.value); // the IP source
  store_be16(f.data() + 14 + 10, 0);
  store_be16(f.data() + 14 + 10, ip::checksum(std::span(f).subspan(14, 20)));
  peer.send(f);
  advance(n, milliseconds(10));
  CHECK_EQ(peer.count(ethernet::type_ipv4, ip::proto::tcp), 0u); // no SYN-ACK, no RST
  // The same SYN from a unicast source is answered (the frame itself is good).
  peer.send(syn_frame(h.port.mac(), addr(2), 4000, 1));
  advance(n, milliseconds(10));
  CHECK_EQ(peer.count(ethernet::type_ipv4, ip::proto::tcp), 1u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}
