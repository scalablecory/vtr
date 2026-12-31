// netstack_ipv4_test: path MTU and static routes, through the router in ipv4_test.hpp.
#include "ipv4_test.hpp"

// --- Path MTU (RFC 1191, RFC 4821) ----------------------------------------------------------

namespace {
task<void> send_sized(net::udp_socket& s, buffer_pool& pool, std::uint32_t size,
                      io::ipv4_endpoint to, io::result<std::size_t>* out) {
  auto b = pool.try_acquire();
  b.append(size);
  try {
    auto r = co_await s.send_to(std::move(b), to);
    *out = r.status;
  } catch (const vtr::invalid_argument& f) { // a datagram over the path with dont_fragment
    *out = std::unexpected(f.code());
  }
}
} // namespace

TEST_CASE("netstack-ipv4: fragmentation needed lowers the path MTU; data resent at once") {
  sim_network n(31);
  add_routed_hosts(n);
  router r(n, 1000, true);
  auto& a = n.hosts[0]->net;
  net::tcp_stream client, server;
  REQUIRE(n.run(open_pair(n, &client, &server), seconds(5)));
  CHECK_EQ(a.path_mtu(far(2)), 1500);
  std::size_t got = 0;
  const instant start = n.w.now();
  REQUIRE(n.run(push(client, server, 30000, &got), seconds(30)));
  CHECK_EQ(got, 30000u);
  // Resent as soon as the ICMP arrived, not after the retransmission timeout (1 s).
  CHECK(n.w.now() - start < milliseconds(100));
  CHECK_EQ(a.path_mtu(far(2)), 1000);
  CHECK_EQ(a.stats().path_mtu_lowered, 1u);
  CHECK_EQ(a.stats().tcp_rto_expiries, 0u);
  CHECK(r.dropped >= 1);
  CHECK(r.icmp_sent >= 1);
  CHECK(r.largest_forwarded <= 1000);
  // A new connection to the same destination starts from the estimate: nothing dropped.
  const auto dropped = r.dropped;
  net::tcp_stream c2, s2;
  REQUIRE(n.run(open_pair(n, &c2, &s2), seconds(5)));
  got = 0;
  REQUIRE(n.run(push(c2, s2, 10000, &got), seconds(30)));
  CHECK_EQ(got, 10000u);
  CHECK_EQ(r.dropped, dropped);
}

TEST_CASE("netstack-ipv4: static routes: the longest matching prefix, on-link routes, else the "
          "gateway") {
  sim_network n(41);
  add_routed_hosts(n);
  auto& a = n.hosts[0]->net;
  const auto net10 = [](std::uint8_t b, std::uint8_t c, std::uint8_t d) {
    return io::ipv4_address::from_octets(10, b, c, d);
  };
  const ip::route routes[] = {
      {net10(9, 0, 0), 16, addr(7)}, {net10(9, 3, 0), 24, addr(8)}, {net10(10, 0, 0), 16, {}}};
  CHECK_EQ(a.set_routes(routes), 3u);
  CHECK(a.next_hop(net10(9, 1, 1)) == addr(7));
  CHECK(a.next_hop(net10(9, 3, 4)) == addr(8));          // the longer prefix wins, in any order
  CHECK(a.next_hop(net10(10, 5, 5)) == net10(10, 5, 5)); // on the link
  CHECK(a.next_hop(io::ipv4_address::from_octets(8, 8, 8, 8)) == addr(254));
  CHECK(a.next_hop(addr(5)) == addr(5)); // the subnet before any route
  const ip::route reversed[] = {routes[1], routes[0]};
  a.set_routes(reversed);
  CHECK(a.next_hop(net10(9, 3, 4)) == addr(8));
  CHECK(a.next_hop(net10(9, 4, 4)) == addr(7));
  // Past the table (4 by default): kept up to it, the rest counted.
  const ip::route six[] = {routes[0], routes[1], routes[2], routes[0], routes[1], routes[2]};
  CHECK_EQ(a.set_routes(six), 4u);
  CHECK_EQ(a.static_routes().size(), 4u);
  CHECK_EQ(a.stats().routes_dropped, 2u);
  a.set_routes({});
  CHECK(a.next_hop(net10(9, 3, 4)) == addr(254));
  // Without a gateway, a route is the only way off the link: TCP to far(2) goes through it.
  a.configure({addr(1), 24, {}});
  CHECK(a.next_hop(far(2)).is_any());
  const ip::route via[] = {{far(0), 24, addr(254)}};
  a.set_routes(via);
  router r(n, 1500, true);
  net::tcp_stream client, server;
  REQUIRE(n.run(open_pair(n, &client, &server), seconds(5)));
  std::size_t got = 0;
  REQUIRE(n.run(push(client, server, 5000, &got), seconds(5)));
  CHECK_EQ(got, 5000u);
  CHECK(r.forwarded > 0);
}

TEST_CASE("netstack-ipv4: the interface MTU (DHCP option 26) sizes segments, live and new; "
          "from 68 to the device's") {
  sim_network n(42);
  add_routed_hosts(n);
  router r(n, 1000, false); // drops larger frames, sends no ICMP: only the MTU avoids it
  auto& a = n.hosts[0]->net;
  CHECK_EQ(a.interface_mtu(), 1500);
  // A link under 576 is taken as it is (review P9A-7: it was raised to 576, above it).
  a.set_interface_mtu(500);
  CHECK_EQ(a.interface_mtu(), 500);
  CHECK_EQ(a.path_mtu(far(2)), 500);
  a.set_interface_mtu(60);
  CHECK_EQ(a.interface_mtu(), 68);
  a.set_interface_mtu(9000);
  CHECK_EQ(a.interface_mtu(), 1500);
  net::tcp_stream client, server;
  REQUIRE(n.run(open_pair(n, &client, &server), seconds(5)));
  // A live connection takes it at once.
  a.set_interface_mtu(1000);
  CHECK_EQ(a.interface_mtu(), 1000);
  CHECK_EQ(a.path_mtu(far(2)), 1000);
  std::size_t got = 0;
  REQUIRE(n.run(push(client, server, 30000, &got), seconds(5)));
  CHECK_EQ(got, 30000u);
  CHECK_EQ(r.dropped, 0u);
  CHECK(r.largest_forwarded <= 1000);
  // A new connection offers an MSS that fits (960): the far side's data fits too.
  net::tcp_stream c2, s2;
  REQUIRE(n.run(open_pair(n, &c2, &s2), seconds(5)));
  r.largest_forwarded = 0;
  got = 0;
  REQUIRE(n.run(push(s2, c2, 30000, &got), seconds(5)));
  CHECK_EQ(got, 30000u);
  CHECK_EQ(r.dropped, 0u);
  CHECK(r.largest_forwarded <= 1000);
  // Back to the device's.
  a.set_interface_mtu(0);
  CHECK_EQ(a.interface_mtu(), 1500);
}

TEST_CASE("netstack-ipv4: an interface MTU under 576 bounds a live connection's segments "
          "(review P9A-7)") {
  sim_network n(43);
  add_routed_hosts(n);
  router r(n, 1500, false); // drops larger frames, sends no ICMP: only the MTU avoids it
  auto& a = n.hosts[0]->net;
  net::tcp_stream client, server;
  REQUIRE(n.run(open_pair(n, &client, &server), seconds(5)));
  // Full-sized data in flight when the link becomes a 500-byte one and DHCP's option 26
  // says so: the 536-byte floor against forged ICMP is not one on the host's own link.
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  std::size_t got = 0;
  start_detached(push(client, server, 30000, &got), &hook);
  REQUIRE(n.run_until([&] { return got > 0; }, seconds(5)));
  CHECK(r.largest_forwarded > 1000);
  r.mtu = r.reported = 500;
  r.largest_forwarded = 0;
  a.set_interface_mtu(500);
  REQUIRE(n.run_until([&] { return hook.done; }, seconds(10)));
  CHECK_EQ(got, 30000u);
  CHECK(r.largest_forwarded <= 500);
  // A new connection offers 460 and sends within it from the start.
  net::tcp_stream c2, s2;
  REQUIRE(n.run(open_pair(n, &c2, &s2), seconds(5)));
  got = 0;
  REQUIRE(n.run(push(c2, s2, 30000, &got), seconds(10)));
  CHECK_EQ(got, 30000u);
  CHECK(r.largest_forwarded <= 500);
}

TEST_CASE("netstack-ipv4: a router without next-hop MTU walks the plateaus; floor 576") {
  sim_network n(32);
  add_routed_hosts(n);
  router r(n, 600, true);
  r.reported = 0; // pre-RFC 1191 router
  auto& a = n.hosts[0]->net;
  net::tcp_stream client, server;
  REQUIRE(n.run(open_pair(n, &client, &server), seconds(5)));
  std::size_t got = 0;
  REQUIRE(n.run(push(client, server, 20000, &got), seconds(30)));
  CHECK_EQ(got, 20000u);
  // Down the plateaus below each quoted length (1492, 1006, 508), clamped to 576 (RFC 1191
  // 7 table; RFC 8900 floor). A short segment can skip a plateau, so at least two steps.
  CHECK_EQ(a.path_mtu(far(2)), 576);
  CHECK(a.stats().path_mtu_lowered >= 2);
  CHECK(a.stats().path_mtu_clamped >= 1);
  CHECK(r.largest_forwarded <= 576);
}

TEST_CASE("netstack-ipv4: a path that drops large segments silently is detected (black hole)") {
  sim_network n(33);
  add_routed_hosts(n);
  router r(n, 1000, false);
  auto& a = n.hosts[0]->net;
  net::tcp_stream client, server;
  REQUIRE(n.run(open_pair(n, &client, &server), seconds(5)));
  std::size_t got = 0;
  REQUIRE(n.run(push(client, server, 20000, &got), seconds(60)));
  CHECK_EQ(got, 20000u);
  CHECK_EQ(a.stats().path_mtu_black_holes, 1u);
  CHECK_EQ(a.path_mtu(far(2)), 576);
  CHECK(r.icmp_sent == 0);
  // From now on; before it, a tail of up to 1000 bytes got through.
  r.largest_forwarded = 0;
  got = 0;
  REQUIRE(n.run(push(client, server, 20000, &got), seconds(60)));
  CHECK_EQ(got, 20000u);
  CHECK(r.largest_forwarded > 0);
  CHECK(r.largest_forwarded <= 576);
}

namespace {
// A router's fragmentation-needed error (next-hop MTU 300) quoting a datagram from `from`
// to `to` with `seq` where a TCP sequence number sits.
template <class Router>
auto frag_needed_quoting(Router& r, io::ipv4_endpoint from, io::ipv4_endpoint to,
                         std::uint8_t proto, std::uint32_t seq) {
  std::vector<std::byte> body(8 + 28);
  body[0] = std::byte{ip::icmp::dest_unreachable};
  body[1] = std::byte{ip::icmp::fragmentation_needed};
  store_be16(body.data() + 6, 300);
  auto q = std::span(body).subspan(8);
  q[0] = std::byte{0x45};
  store_be16(q.data() + 2, 1500);
  store_be16(q.data() + 6, 0x4000);
  q[8] = std::byte{64};
  q[9] = std::byte{proto};
  store_be32(q.data() + 12, from.address().value);
  store_be32(q.data() + 16, to.address().value);
  store_be16(q.data() + 20, from.port());
  store_be16(q.data() + 22, to.port());
  store_be32(q.data() + 24, seq);
  store_be16(body.data() + 2, ip::checksum(body));
  return r.icmp_frame(from.address(), body);
}
} // namespace

TEST_CASE("netstack-ipv4: fragmentation needed quoting no TCP data in flight is ignored (RFC "
          "5927 4.1)") {
  sim_network n(34);
  add_routed_hosts(n);
  router r(n, 1500, true);
  auto& a = n.hosts[0]->net;
  net::tcp_stream client, server;
  REQUIRE(n.run(open_pair(n, &client, &server), seconds(5)));
  std::size_t got = 0;
  REQUIRE(n.run(push(client, server, 5000, &got), seconds(5)));
  // An idle connection has nothing in flight: an error quoting any sequence number is
  // forged or stale, and must not shrink the path.
  const auto ignored = a.stats().icmp_errors_ignored;
  r.send(frag_needed_quoting(r, client.local_endpoint(), {far(2), 80}, ip::proto::tcp, 12345));
  advance(n, milliseconds(10));
  CHECK_EQ(a.stats().icmp_errors_ignored, ignored + 1);
  CHECK_EQ(a.path_mtu(far(2)), 1500);
  CHECK_EQ(a.stats().path_mtu_lowered, 0u);
}

TEST_CASE("netstack-ipv4: UDP learns the path MTU, floored at 576; with dont_fragment it "
          "refuses larger sends") {
  sim_network n(34);
  add_routed_hosts(n);
  router r(n, 1500, true);
  auto& a = n.hosts[0]->net;
  // UDP has no sequence to check: the error is taken, with the 576 floor, and reported.
  auto s = a.udp_bind(5353);
  r.send(frag_needed_quoting(r, {addr(1), 5353}, {far(2), 9}, ip::proto::udp, 0));
  advance(n, milliseconds(10));
  CHECK_EQ(a.path_mtu(far(2)), 576);
  CHECK_EQ(a.stats().path_mtu_clamped, 1u);
  auto e = s.take_error();
  REQUIRE(e.has_value());
  CHECK_EQ(e->code, ip::icmp::fragmentation_needed);
  CHECK_EQ(e->mtu, 576);
  // With dont_fragment, a datagram over the path MTU is refused (DF is set; it would be
  // dropped on the way); without, it goes in fragments.
  fixed_buffer_pool<2048, 4> pool;
  io::result<std::size_t> big{0}, small{0}, fragmented{0};
  s.set_dont_fragment(true);
  REQUIRE(n.run(send_sized(s, pool, 1000, {far(2), 9}, &big), seconds(1)));
  REQUIRE(n.run(send_sized(s, pool, 500, {far(2), 9}, &small), seconds(1)));
  CHECK(!big.has_value() && big.error() == io::error::message_too_long); // thrown
  CHECK(small.has_value());
  CHECK_EQ(a.stats().datagrams_fragmented, 0u);
  s.set_dont_fragment(false);
  REQUIRE(n.run(send_sized(s, pool, 1000, {far(2), 9}, &fragmented), seconds(1)));
  CHECK(fragmented.has_value());
  CHECK_EQ(a.stats().datagrams_fragmented, 1u);
  CHECK_EQ(a.stats().fragments_sent, 2u); // 552 + 456 (the 8-byte header first)
}

TEST_CASE("netstack-ipv4: a UDP datagram larger than the path goes in fragments the other "
          "stack reassembles") {
  fixed_buffer_pool<4096, 4> reasm;
  sim_network n(17);
  auto& a = n.add_host(1);
  auto& b = n.add_host(2);
  b.net.enable_reassembly(reasm);
  auto tx = a.net.udp_bind(7000);
  auto rx = b.net.udp_bind(7001);
  fixed_buffer_pool<4096, 4> pool;
  std::vector<std::byte> got;
  n.ex.spawn(receive_one(rx, pool, &got));
  vtr::lease l = pool.try_acquire();
  auto w = l.append(3000);
  for (std::size_t i = 0; i < w.size(); ++i)
    w[i] = static_cast<std::byte>(i * 31 + 7);
  const std::vector<std::byte> sent(w.begin(), w.end());
  auto r = tx.send_to(std::move(l), {addr(2), 7001}); // completes at once
  CHECK(r.result.status.has_value() && *r.result.status == 3000u);
  REQUIRE(n.run_until([&] { return !got.empty(); }, seconds(2)));
  CHECK(got == sent);
  CHECK_EQ(a.net.stats().datagrams_fragmented, 1u);
  CHECK_EQ(a.net.stats().fragments_sent, 3u); // 1480 + 1480 + 48 of 3008
  CHECK_EQ(b.net.stats().reassembled, 1u);
}

TEST_CASE("netstack-ipv4: a lowered path MTU ages out and grows back (RFC 1191 6.3)") {
  sim_network n(35);
  add_routed_hosts(n);
  router r(n, 1000, true);
  auto& a = n.hosts[0]->net;
  net::tcp_stream client, server;
  REQUIRE(n.run(open_pair(n, &client, &server), seconds(5)));
  std::size_t got = 0;
  REQUIRE(n.run(push(client, server, 10000, &got), seconds(30)));
  CHECK_EQ(a.path_mtu(far(2)), 1000);
  // The path gets better; after 10 minutes the estimate is dropped and the same connection
  // sends full-sized segments again.
  r.mtu = 1500;
  advance(n, seconds(599));
  CHECK_EQ(a.path_mtu(far(2)), 1000);
  advance(n, seconds(2));
  CHECK_EQ(a.path_mtu(far(2)), 1500);
  CHECK_EQ(a.stats().path_mtu_expired, 1u);
  r.largest_forwarded = 0;
  got = 0;
  REQUIRE(n.run(push(client, server, 10000, &got), seconds(30)));
  CHECK_EQ(got, 10000u);
  CHECK_EQ(r.largest_forwarded, 1500);
}
