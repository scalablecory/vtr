// Stack-level tests for the IPv4 layer added in phase 6b: option handling, fragment
// reassembly, ICMP error generation and delivery, IGMPv2 timers and leave, and ongoing ARP
// address defense. A raw peer on the simulated segment crafts frames and captures replies.
#include "sim_network.hpp"

#include <cstring>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/udp/udp.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using net::testing::sim_network;

namespace {
const io::mac_address peer_mac{{0x02, 0, 0, 0, 0, 0x99}};

struct raw_peer {
  sim::packet_port port;
  fixed_buffer_pool<2048, 64> pool;
  std::vector<std::vector<std::byte>> captured;
  io::cancel_source stop;
  explicit raw_peer(sim::ethernet_segment& seg) : port(seg, peer_mac) {}
  void send(std::span<const std::byte> f) {
    auto l = pool.try_acquire();
    std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    (void)port.try_transmit(std::move(l));
  }
  // Frames of `ethertype` (and IP protocol `proto`, if nonzero) captured so far.
  std::size_t count(std::uint16_t ethertype, std::uint8_t proto = 0, int type = -1) const {
    std::size_t n = 0;
    for (auto& f : captured) {
      if (f.size() < 14 || load_be16(f.data() + 12) != ethertype)
        continue;
      if (proto && (f.size() < 34 || std::to_integer<std::uint8_t>(f[23]) != proto))
        continue;
      if (type >= 0) {
        const std::size_t ihl = (std::to_integer<std::size_t>(f[14]) & 0xf) * 4;
        if (f.size() <= 14 + ihl || std::to_integer<int>(f[14 + ihl]) != type)
          continue;
      }
      ++n;
    }
    return n;
  }
};

task<void> capture(raw_peer& p) {
  while (!p.stop.requested()) {
    auto r = co_await p.port.receive(p.pool.try_acquire(), p.stop.token());
    if (!r.status)
      co_return;
    auto b = r.buffer.bytes();
    p.captured.emplace_back(b.begin(), b.end());
  }
}

// An IPv4 frame from the peer (10.0.0.99) to `dst` carrying `payload`, with the given
// fragment fields and options.
std::vector<std::byte> ipv4_frame(io::mac_address dst_mac, io::ipv4_address dst, std::uint8_t proto,
                                  std::span<const std::byte> payload, std::uint16_t id = 1,
                                  std::uint16_t frag_off8 = 0, bool more = false,
                                  std::span<const std::byte> options = {}) {
  const std::size_t hl = 20 + options.size();
  std::vector<std::byte> f(14 + hl + payload.size());
  ethernet::write(f, {dst_mac, peer_mac, ethernet::type_ipv4});
  auto ipb = std::span(f).subspan(14);
  ipb[0] = std::byte(static_cast<std::uint8_t>(0x40 | (hl / 4)));
  store_be16(ipb.data() + 2, static_cast<std::uint16_t>(hl + payload.size()));
  store_be16(ipb.data() + 4, id);
  store_be16(ipb.data() + 6, static_cast<std::uint16_t>((more ? 0x2000 : 0) | frag_off8));
  ipb[8] = std::byte{64};
  ipb[9] = std::byte{proto};
  store_be32(ipb.data() + 12, addr(99).value);
  store_be32(ipb.data() + 16, dst.value);
  if (!options.empty())
    std::memcpy(ipb.data() + 20, options.data(), options.size());
  store_be16(ipb.data() + 10, ip::checksum(ipb.first(hl)));
  std::memcpy(ipb.data() + hl, payload.data(), payload.size());
  return f;
}

std::vector<std::byte> udp_datagram(io::ipv4_address dst, std::uint16_t dport, std::size_t n,
                                    int seed) {
  std::vector<std::byte> d(udp::header_size + n);
  for (std::size_t i = 0; i < n; ++i)
    d[udp::header_size + i] =
        static_cast<std::byte>((i * 13 + static_cast<std::size_t>(seed)) & 0xff);
  udp::finish(d, 4000, dport, addr(99), dst);
  return d;
}

// Answers the stack's ARP requests for 10.0.0.99 so its replies leave.
std::vector<std::byte> arp_reply_to(io::mac_address host_mac, io::ipv4_address host_ip) {
  std::vector<std::byte> arp(60);
  ethernet::write(arp, {host_mac, peer_mac, ethernet::type_arp});
  ethernet::write_arp(std::span(arp).subspan(14),
                      {ethernet::arp_op::reply, peer_mac, addr(99), host_mac, host_ip});
  return arp;
}

// Advances virtual time by `d` even when nothing else is scheduled, running everything due.
void advance(sim_network& n, duration d) {
  const instant until = n.w.now() + d;
  n.w.at(until, [] {});
  n.run_until([&] { return n.w.now() >= until; }, d + seconds(1));
}

task<void> receive_one(net::udp_socket& s, buffer_pool& pool, std::vector<std::byte>* out) {
  auto r = co_await s.receive_from(pool.try_acquire());
  if (r.status) {
    auto b = r.buffer.bytes();
    out->assign(b.begin(), b.end());
  }
}
} // namespace

TEST_CASE("netstack-ipv4: fragmented UDP is reassembled in any order") {
  fixed_buffer_pool<4096, 4> reasm; // outlives the stack
  sim_network n(11);
  auto& h = n.add_host(2);
  h.net.enable_reassembly(reasm);
  fixed_buffer_pool<4096, 4> rx;
  auto sock = h.net.udp_bind(5000);
  REQUIRE(sock.has_value());
  raw_peer peer(n.seg);
  const auto dgram = udp_datagram(addr(2), 5000, 3000, 1);
  std::vector<std::byte> got;
  n.ex.spawn(receive_one(*sock, rx, &got));
  // Three fragments, sent last first.
  const std::span<const std::byte> d(dgram);
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, d.subspan(2960), 7, 370, false));
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, d.subspan(1480, 1480), 7, 185, true));
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, d.first(1480), 7, 0, true));
  REQUIRE(n.run_until([&] { return !got.empty(); }, seconds(2)));
  CHECK_EQ(got.size(), 3000u);
  CHECK(std::memcmp(got.data(), dgram.data() + udp::header_size, 3000) == 0);
  CHECK_EQ(h.net.stats().reassembled, 1u);
  CHECK_EQ(h.net.stats().fragments_received, 3u);
  CHECK_EQ(reasm.available(), 4u); // the lease went back after delivery
}

TEST_CASE("netstack-ipv4: an echo request larger than a frame gets a truncated reply") {
  // RFC 1122 3.2.2.6: without fragmentation on send, the reply MUST be truncated to the
  // maximum transmission size and sent.
  fixed_buffer_pool<4096, 4> reasm;
  sim_network n(12);
  auto& h = n.add_host(2);
  h.net.enable_reassembly(reasm);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  std::vector<std::byte> echo(8 + 3000);
  echo[0] = std::byte{ip::icmp::echo_request};
  store_be16(echo.data() + 4, 0x1234); // identifier
  store_be16(echo.data() + 6, 7);      // sequence
  for (std::size_t i = 8; i < echo.size(); ++i)
    echo[i] = static_cast<std::byte>(i * 7);
  store_be16(echo.data() + 2, ip::checksum(echo));
  const std::span<const std::byte> d(echo);
  peer.captured.clear();
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, d.first(1480), 9, 0, true));
  peer.send(
      ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, d.subspan(1480, 1480), 9, 185, true));
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, d.subspan(2960), 9, 370, false));
  advance(n, milliseconds(5));
  REQUIRE(peer.count(ethernet::type_ipv4, ip::proto::icmp, ip::icmp::echo_reply) == 1u);
  for (auto& f : peer.captured) {
    if (f.size() < 34 || std::to_integer<std::uint8_t>(f[23]) != ip::proto::icmp)
      continue;
    const auto reply = std::span<const std::byte>(f).subspan(34);
    CHECK_EQ(load_be16(f.data() + 16), 1500u); // IP total length: one full frame
    CHECK_EQ(reply.size(), 1480u);
    CHECK_EQ(ip::checksum(reply), 0u);
    CHECK_EQ(load_be16(reply.data() + 4), 0x1234u);
    CHECK_EQ(load_be16(reply.data() + 6), 7u);
    CHECK(std::memcmp(reply.data() + 8, echo.data() + 8, 1472) == 0);
  }
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: overlapping fragments discard the datagram; timeouts send ICMP") {
  fixed_buffer_pool<4096, 2> reasm; // outlives the stack
  sim_network n(12);
  auto& h = n.add_host(2);
  h.net.enable_reassembly(reasm);
  auto sock = h.net.udp_bind(5000);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  const auto dgram = udp_datagram(addr(2), 5000, 2000, 2);
  const std::span<const std::byte> d(dgram);
  // Overlap: the second fragment rewrites bytes of the first.
  auto evil = dgram;
  evil[1000] = std::byte{0xee};
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, d.first(1008), 8, 0, true));
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, std::span(evil).subspan(1000), 8, 125,
                       false));
  advance(n, milliseconds(10));
  CHECK_EQ(h.net.stats().reassembly_overlaps, 1u);
  CHECK_EQ(h.net.stats().reassembled, 0u);
  CHECK_EQ(reasm.available(), 2u);
  // Fragment zero only: after the timeout the datagram is dropped and the source told
  // (ICMP time exceeded, code 1).
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, d.first(1008), 9, 0, true));
  advance(n, seconds(31));
  CHECK_EQ(h.net.stats().reassembly_timeouts, 1u);
  CHECK_EQ(peer.count(ethernet::type_ipv4, ip::proto::icmp, ip::icmp::time_exceeded), 1u);
  CHECK_EQ(reasm.available(), 2u);
  // Only a later fragment: timeout without ICMP.
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, d.subspan(1000), 10, 125, false));
  advance(n, seconds(31));
  CHECK_EQ(h.net.stats().reassembly_timeouts, 2u);
  CHECK_EQ(peer.count(ethernet::type_ipv4, ip::proto::icmp, ip::icmp::time_exceeded), 1u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: more datagrams in progress than slots evicts the oldest") {
  fixed_buffer_pool<4096, 8> reasm; // outlives the stack
  sim_network n(13);
  auto& h = n.add_host(2);
  h.net.enable_reassembly(reasm);
  raw_peer peer(n.seg);
  const auto dgram = udp_datagram(addr(2), 5000, 2000, 3);
  for (std::uint16_t id = 1; id <= 6; ++id) {
    peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, std::span(dgram).first(1008), id, 0,
                         true));
    advance(n, milliseconds(1));
  }
  CHECK_EQ(h.net.stats().reassembly_evictions, 2u); // 4 slots
  CHECK_EQ(reasm.available(), 4u);
}

TEST_CASE("netstack-ipv4: without reassembly, fragments are dropped and counted") {
  sim_network n(14);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  const auto dgram = udp_datagram(addr(2), 5000, 100, 4);
  peer.send(
      ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, std::span(dgram).first(64), 1, 0, true));
  advance(n, milliseconds(1));
  CHECK_EQ(h.net.stats().fragments_dropped, 1u);
}

TEST_CASE("netstack-ipv4: source-routed and malformed options are dropped; others ignored") {
  sim_network n(15);
  auto& h = n.add_host(2);
  fixed_buffer_pool<2048, 4> rx;
  auto sock = h.net.udp_bind(5000);
  raw_peer peer(n.seg);
  const auto dgram = udp_datagram(addr(2), 5000, 10, 5);
  const std::byte lsrr[8] = {std::byte{131}, std::byte{7}, std::byte{4}, std::byte{10},
                             std::byte{0},   std::byte{0}, std::byte{9}, std::byte{0}};
  const std::byte bad[4] = {std::byte{0x99}, std::byte{9}, std::byte{0}, std::byte{0}};
  const std::byte rr[8] = {std::byte{7}, std::byte{7}, std::byte{4}, std::byte{0},
                           std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}};
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, dgram, 1, 0, false, lsrr));
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, dgram, 2, 0, false, bad));
  std::vector<std::byte> got;
  n.ex.spawn(receive_one(*sock, rx, &got));
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, dgram, 3, 0, false, rr));
  REQUIRE(n.run_until([&] { return !got.empty(); }, seconds(1)));
  CHECK_EQ(got.size(), 10u);
  CHECK_EQ(h.net.stats().source_routed_dropped, 1u);
  CHECK_EQ(h.net.stats().bad_options, 1u);
}

namespace {
task<void> send_to_closed(net::udp_socket& s, buffer_pool& pool, io::ipv4_endpoint to) {
  auto l = pool.try_acquire();
  l.append(4);
  (void)co_await s.send_to(std::move(l), to);
}
} // namespace

TEST_CASE("netstack-ipv4: port unreachable reaches the sending UDP socket") {
  sim_network n(16);
  auto& a = n.add_host(1);
  auto& b = n.add_host(2);
  fixed_buffer_pool<2048, 8> pool;
  auto s = a.net.udp_bind(4444);
  REQUIRE(s.has_value());
  n.ex.spawn(send_to_closed(*s, pool, {addr(2), 9999}));
  REQUIRE(n.run_until([&] { return b.net.stats().icmp_errors_sent == 1; }, seconds(2)));
  REQUIRE(n.run_until([&] { return a.net.stats().icmp_errors_received == 1; }, seconds(1)));
  auto e = s->take_error();
  REQUIRE(e.has_value());
  CHECK_EQ(e->type, ip::icmp::dest_unreachable);
  CHECK_EQ(e->code, ip::icmp::port_unreachable);
  CHECK(e->destination == (io::ipv4_endpoint{addr(2), 9999}));
  CHECK(!s->take_error().has_value());
  // Broadcast to a closed port: no error (RFC 1122 3.2.2).
  n.ex.spawn(send_to_closed(*s, pool, {io::ipv4_address::broadcast(), 9999}));
  advance(n, milliseconds(100));
  CHECK_EQ(b.net.stats().icmp_errors_sent, 1u);
  CHECK_EQ(b.net.stats().udp_no_port, 2u);
}

TEST_CASE("netstack-ipv4: ICMP errors are rate limited; unknown protocols get one") {
  sim_network n(17);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  const auto dgram = udp_datagram(addr(2), 9, 4, 6);
  for (int i = 0; i < 40; ++i)
    peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, dgram,
                         static_cast<std::uint16_t>(i + 1)));
  advance(n, milliseconds(5));
  CHECK_EQ(h.net.stats().icmp_errors_sent, 10u); // the burst
  CHECK_EQ(h.net.stats().icmp_errors_rate_limited, 30u);
  advance(n, seconds(1)); // refills 10 per second
  const std::byte junk[8]{};
  peer.send(ipv4_frame(h.port.mac(), addr(2), 99, junk, 100));
  advance(n, milliseconds(5));
  CHECK_EQ(h.net.stats().unknown_protocol, 1u);
  CHECK_EQ(h.net.stats().icmp_errors_sent, 11u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
  CHECK_EQ(peer.count(ethernet::type_ipv4, ip::proto::icmp, ip::icmp::dest_unreachable), 11u);
}

namespace {
task<void> connect_expect(net::stack& st, io::ipv4_endpoint to, io::error* out) {
  auto s = co_await st.tcp_connect(to);
  *out = s ? io::error{} : s.error();
}

// An ICMP port-unreachable from 10.0.0.99 quoting the TCP segment in `syn_frame`, with its
// sequence number replaced by `seq`.
std::vector<std::byte> icmp_about(const std::vector<std::byte>& syn_frame, io::mac_address to_mac,
                                  io::ipv4_address to, std::uint32_t seq) {
  std::vector<std::byte> body(8 + 28);
  body[0] = std::byte{ip::icmp::dest_unreachable};
  body[1] = std::byte{ip::icmp::port_unreachable};
  std::memcpy(body.data() + 8, syn_frame.data() + 14, 28);
  store_be32(body.data() + 8 + 20 + 4, seq); // the quoted sequence number
  store_be16(body.data() + 2, ip::checksum(body));
  return ipv4_frame(to_mac, to, ip::proto::icmp, body);
}
} // namespace

TEST_CASE("netstack-ipv4: ICMP errors for TCP are checked against the window (RFC 5927)") {
  sim_network n(18);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  io::error result = io::error::io_failure;
  n.ex.spawn(connect_expect(h.net, {addr(99), 80}, &result));
  REQUIRE(n.run_until([&] { return peer.count(ethernet::type_ipv4, ip::proto::tcp) >= 1; },
                      seconds(1)));
  std::vector<std::byte> syn;
  for (auto& f : peer.captured)
    if (f.size() >= 54 && load_be16(f.data() + 12) == ethernet::type_ipv4 &&
        std::to_integer<std::uint8_t>(f[23]) == ip::proto::tcp)
      syn = f;
  const std::uint32_t iss = load_be32(syn.data() + 34 + 4);
  // A forged error with a sequence number outside the window is ignored.
  peer.send(icmp_about(syn, h.port.mac(), addr(2), iss + 100000));
  advance(n, milliseconds(10));
  CHECK_EQ(result, io::error::io_failure); // still connecting
  CHECK_EQ(h.net.stats().icmp_errors_ignored, 1u);
  // The real one: port unreachable is a hard error in SYN-SENT.
  peer.send(icmp_about(syn, h.port.mac(), addr(2), iss));
  REQUIRE(n.run_until([&] { return result != io::error::io_failure; }, seconds(1)));
  CHECK_EQ(result, io::error::connection_refused);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: IGMP reports, delayed query responses, suppression and leave") {
  sim_network n(19);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  const auto g = io::ipv4_address::from_octets(224, 0, 0, 251);
  auto igmp_count = [&](int type) {
    return peer.count(ethernet::type_ipv4, ip::proto::igmp, type);
  };
  h.net.join_group(g);
  advance(n, seconds(11));
  CHECK_EQ(igmp_count(ip::igmp::v2_report), 2u); // unsolicited report and its repeat
  for (auto& f : peer.captured) {                // TTL 1 and Router Alert (RFC 2236 section 2)
    if (f.size() < 34 || load_be16(f.data() + 12) != ethernet::type_ipv4 ||
        std::to_integer<std::uint8_t>(f[23]) != ip::proto::igmp)
      continue;
    auto pk = ip::parse(std::span(f).subspan(14), true);
    REQUIRE(pk.has_value());
    CHECK_EQ(pk->h.ttl, 1);
    CHECK_EQ(pk->h.header_length, 24);
    CHECK_EQ(std::to_integer<int>(pk->options[0]), ip::option::router_alert);
    CHECK_EQ(ip::check_options(pk->options), ip::options_verdict::ok);
  }
  // A general query with a 1 s max response time: one report within 1 s, not at once.
  std::byte q[8]{};
  q[0] = std::byte{ip::igmp::membership_query};
  q[1] = std::byte{10};
  store_be16(q + 2, ip::checksum(q));
  peer.send(
      ipv4_frame(io::mac_address::for_ipv4_multicast(io::ipv4_address::from_octets(224, 0, 0, 1)),
                 io::ipv4_address::from_octets(224, 0, 0, 1), ip::proto::igmp, q));
  advance(n, microseconds(10));
  CHECK_EQ(igmp_count(ip::igmp::v2_report), 2u);
  advance(n, seconds(1));
  CHECK_EQ(igmp_count(ip::igmp::v2_report), 3u);
  // Another query, then another member's report arrives first: ours is suppressed, and as
  // we were not the last reporter, leaving sends nothing.
  peer.send(
      ipv4_frame(io::mac_address::for_ipv4_multicast(io::ipv4_address::from_octets(224, 0, 0, 1)),
                 io::ipv4_address::from_octets(224, 0, 0, 1), ip::proto::igmp, q));
  std::byte rep[8]{};
  ip::igmp::write(rep, ip::igmp::v2_report, g);
  peer.send(ipv4_frame(io::mac_address::for_ipv4_multicast(g), g, ip::proto::igmp, rep));
  advance(n, seconds(2));
  CHECK_EQ(igmp_count(ip::igmp::v2_report), 3u); // ours was suppressed
  h.net.leave_group(g);
  advance(n, milliseconds(10));
  CHECK_EQ(igmp_count(ip::igmp::leave), 0u);
  // Join again (we report, so we are the last reporter) and leave: a Leave goes out.
  h.net.join_group(g);
  h.net.leave_group(g);
  advance(n, seconds(11));
  CHECK_EQ(igmp_count(ip::igmp::leave), 1u);
  CHECK_EQ(h.net.stats().igmp_leaves, 1u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: the configured address is defended once, then given up") {
  sim_network n(20);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  auto claim = [&] {
    std::vector<std::byte> arp(60);
    ethernet::write(arp, {io::mac_address::broadcast(), peer_mac, ethernet::type_arp});
    ethernet::write_arp(std::span(arp).subspan(14),
                        {ethernet::arp_op::request, peer_mac, addr(2), {}, addr(2)});
    peer.send(arp);
  };
  claim();
  advance(n, seconds(1));
  CHECK_EQ(h.net.stats().address_defended, 1u);
  CHECK(!h.net.address_lost());
  claim(); // second conflict within 10 s
  advance(n, milliseconds(10));
  CHECK(h.net.address_lost());
  h.net.configure({addr(2), 24, {}}); // reconfiguring resets the state
  CHECK(!h.net.address_lost());
  advance(n, seconds(11));
  claim(); // more than 10 s later: defended again
  advance(n, milliseconds(10));
  CHECK(!h.net.address_lost());
  CHECK_EQ(h.net.stats().address_defended, 2u);
}

namespace {
std::vector<std::byte> syn_frame(io::mac_address to_mac, io::ipv4_address to, std::uint16_t sport,
                                 std::uint32_t seq) {
  tcp::segment s;
  s.source_port = sport;
  s.destination_port = 80;
  s.sequence = tcp::seq{seq};
  s.flags = tcp::flag::syn;
  s.window = 8192;
  s.mss = 1460;
  std::vector<std::byte> seg(tcp::header_length(s));
  tcp::write(seg, s, addr(99), to);
  return ipv4_frame(to_mac, to, ip::proto::tcp, seg, sport);
}
} // namespace

TEST_CASE("netstack-ipv4: a SYN flood evicts the oldest half-open connection") {
  sim_network n(21);
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  REQUIRE(l.has_value());
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  // Nobody completes these handshakes. They fill every free slot (32); each SYN beyond
  // that replaces the oldest.
  for (std::uint16_t i = 0; i < 40; ++i) {
    peer.send(syn_frame(h.port.mac(), addr(2), static_cast<std::uint16_t>(30000 + i), 1000u * i));
    advance(n, milliseconds(1));
  }
  CHECK_EQ(h.net.stats().tcp_syn_evicted, 8u);
  CHECK_EQ(h.net.connections_in_use(), 32u);
  CHECK_EQ(h.net.stats().tcp_syn_dropped, 0u);
  // Every SYN was answered, so a legitimate client arriving now is never refused.
  std::size_t synacks = 0;
  for (auto& f : peer.captured)
    if (f.size() >= 54 && load_be16(f.data() + 12) == ethernet::type_ipv4 &&
        std::to_integer<std::uint8_t>(f[23]) == ip::proto::tcp &&
        (std::to_integer<std::uint8_t>(f[34 + 13]) & (tcp::flag::syn | tcp::flag::ack)) ==
            (tcp::flag::syn | tcp::flag::ack))
      ++synacks;
  CHECK(synacks >= 40u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

namespace {
struct capture_sink {
  std::vector<std::vector<std::byte>> frames;
  static io::result<void> transmit(void* ctx, vtr::lease f) noexcept {
    auto b = f.bytes();
    static_cast<capture_sink*>(ctx)->frames.emplace_back(b.begin(), b.end());
    return {};
  }
};
struct fixed_clock {
  instant now() const noexcept { return instant{1'000'000'000}; }
};
} // namespace

TEST_CASE("netstack-ipv4: checksum offload in both directions") {
  fixed_clock clock;
  fixed_buffer_pool<2048, 8> tx, rx;
  std::vector<std::byte> mem(net::stack::tcp_memory_needed());
  net::stack_config cfg{.secret = random::key{3, 4}};
  cfg.mac = io::mac_address{{0x02, 0, 0, 0, 0, 0x02}};
  cfg.ip = {addr(2), 24, {}};
  net::stack st(cfg, time::clock_ref(clock), tx, mem);
  capture_sink out;
  io::packet_capabilities caps;
  caps.tx_checksum_offload = true;
  st.attach(&capture_sink::transmit, &out, caps);
  auto feed = [&](const std::vector<std::byte>& f, bool ok) {
    auto l = rx.try_acquire();
    std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    st.input(std::move(l), ok);
  };
  feed(arp_reply_to(cfg.mac, addr(2)), false);
  // A segment to a closed port with a wrong checksum: dropped unless the device vouched.
  auto syn = syn_frame(cfg.mac, addr(2), 4000, 1);
  syn[14 + 20 + 16] ^= std::byte{0xff};
  feed(syn, false);
  CHECK_EQ(st.stats().bad_tcp, 1u);
  CHECK(out.frames.empty() || load_be16(out.frames.back().data() + 12) != ethernet::type_ipv4);
  feed(syn, true);
  CHECK_EQ(st.stats().bad_tcp, 1u);
  REQUIRE(!out.frames.empty());
  // The RST carries only the pseudo-header sum, for the device to complete.
  const auto& rst = out.frames.back();
  REQUIRE(std::to_integer<int>(rst[23]) == ip::proto::tcp);
  CHECK_EQ(load_be16(rst.data() + 34 + 16),
           ip::partial_checksum(addr(2), addr(99), ip::proto::tcp, 20));
  // Completing it as a device would gives a valid segment.
  auto done = rst;
  std::uint32_t sum = 0;
  for (std::size_t i = 34; i < done.size(); i += 2)
    sum += load_be16(done.data() + i);
  while (sum >> 16)
    sum = (sum & 0xffff) + (sum >> 16);
  store_be16(done.data() + 34 + 16, static_cast<std::uint16_t>(~sum));
  CHECK(tcp::parse(std::span(done).subspan(34), addr(2), addr(99), true).has_value());
}

namespace {
std::vector<std::byte> tcp_frame(io::mac_address to_mac, io::ipv4_address to, std::uint16_t sport,
                                 std::uint32_t seq, std::uint32_t ack, std::uint8_t flags) {
  tcp::segment s;
  s.source_port = sport;
  s.destination_port = 80;
  s.sequence = tcp::seq{seq};
  s.acknowledgment = tcp::seq{ack};
  s.flags = flags;
  s.window = 8192;
  std::vector<std::byte> seg(tcp::header_length(s));
  tcp::write(seg, s, addr(99), to);
  return ipv4_frame(to_mac, to, ip::proto::tcp, seg, sport);
}
// Completes a handshake from port `sport`; returns the server's ISN + 1.
std::uint32_t handshake(sim_network& n, raw_peer& peer, net::testing::sim_host& h,
                        std::uint16_t sport) {
  peer.captured.clear();
  peer.send(syn_frame(h.port.mac(), addr(2), sport, 1000));
  advance(n, milliseconds(1));
  for (auto& f : peer.captured)
    if (f.size() >= 54 && std::to_integer<std::uint8_t>(f[23]) == ip::proto::tcp &&
        load_be16(f.data() + 36) == sport) {
      const std::uint32_t isn = load_be32(f.data() + 38);
      peer.send(tcp_frame(h.port.mac(), addr(2), sport, 1001, isn + 1, tcp::flag::ack));
      advance(n, milliseconds(1));
      return isn + 1;
    }
  return 0;
}
task<void> accept_one(net::tcp_listener& l, io::result<net::tcp_stream>* out) {
  *out = co_await l.accept();
}
} // namespace

TEST_CASE("netstack-ipv4: a connection reset in the accept backlog does not end accept loops") {
  sim_network n(23);
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  REQUIRE(l.has_value());
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  // Established and queued, then reset before anyone accepts it.
  const std::uint32_t snd = handshake(n, peer, h, 40000);
  REQUIRE(snd != 0);
  peer.send(tcp_frame(h.port.mac(), addr(2), 40000, 1001, snd, tcp::flag::rst));
  advance(n, milliseconds(1));
  io::result<net::tcp_stream> r = std::unexpected(io::error::io_failure);
  REQUIRE(n.run(accept_one(*l, &r), seconds(1)));
  REQUIRE(!r.has_value());
  CHECK(r.error() == io::error::connection_aborted); // not canceled: try again
  // The next connection is accepted as usual.
  REQUIRE(handshake(n, peer, h, 40001) != 0);
  REQUIRE(n.run(accept_one(*l, &r), seconds(1)));
  REQUIRE(r.has_value());
  CHECK_EQ(r->peer_endpoint().port, 40001u);
  r->close();
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: closing a listener resets its half-open connections") {
  sim_network n(24);
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  REQUIRE(l.has_value());
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  peer.captured.clear();
  peer.send(syn_frame(h.port.mac(), addr(2), 41000, 1000));
  advance(n, milliseconds(1));
  std::uint32_t isn = 0;
  for (auto& f : peer.captured)
    if (f.size() >= 54 && std::to_integer<std::uint8_t>(f[23]) == ip::proto::tcp &&
        load_be16(f.data() + 36) == 41000)
      isn = load_be32(f.data() + 38);
  REQUIRE(isn != 0);
  REQUIRE(h.net.connections_in_use() == 1u);
  peer.captured.clear();
  l->close();
  advance(n, milliseconds(1));
  CHECK_EQ(h.net.connections_in_use(), 0u);
  bool reset = false;
  for (auto& f : peer.captured)
    if (f.size() >= 54 && std::to_integer<std::uint8_t>(f[23]) == ip::proto::tcp &&
        load_be16(f.data() + 36) == 41000 &&
        (std::to_integer<std::uint8_t>(f[34 + 13]) & tcp::flag::rst))
      reset = true;
  CHECK(reset);
  // The peer's ACK arrives late: no connection takes it, none is left behind.
  peer.send(tcp_frame(h.port.mac(), addr(2), 41000, 1001, isn + 1, tcp::flag::ack));
  advance(n, seconds(1));
  CHECK_EQ(h.net.connections_in_use(), 0u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

namespace {
// Writes 1500-byte leases until one fails, or `last` is set when a write completes;
// records every result.
task<void> write_until_stopped(net::tcp_stream& s, buffer_pool& pool, const bool* last,
                               std::vector<io::result<std::size_t>>* out) {
  for (;;) {
    auto b = pool.try_acquire();
    b.append(1500);
    auto w = co_await s.write(std::move(b));
    out->push_back(w.status);
    if (!w.status || *last)
      co_return;
  }
}
// Reads once, then at once writes a 1500-byte lease (barging past a woken writer).
task<void> read_then_write(net::tcp_stream& s, buffer_pool& pool, io::cancel_token t,
                           io::result<std::size_t>* read, io::result<std::size_t>* wrote) {
  auto r = co_await s.read(pool.try_acquire(), t);
  *read = r.status;
  auto b = pool.try_acquire();
  b.append(1500);
  auto w = co_await s.write(std::move(b), t);
  *wrote = w.status;
}
} // namespace

TEST_CASE("netstack-ipv4: a writer woken for room keeps it against a barging write") {
  sim_network n(25);
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  REQUIRE(l.has_value());
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  const std::uint32_t snd = handshake(n, peer, h, 42000);
  REQUIRE(snd != 0);
  io::result<net::tcp_stream> acc = std::unexpected(io::error::io_failure);
  REQUIRE(n.run(accept_one(*l, &acc), seconds(1)));
  REQUIRE(acc.has_value());
  fixed_buffer_pool<2048, 8> pool;
  io::cancel_source stop;
  bool last = false;
  std::vector<io::result<std::size_t>> writes;
  io::result<std::size_t> read = std::unexpected(io::error::io_failure);
  io::result<std::size_t> barged = std::unexpected(io::error::io_failure);
  // The writer fills the send ring (the peer acknowledges nothing) and waits.
  n.ex.spawn(write_until_stopped(*acc, pool, &last, &writes));
  n.ex.spawn(read_then_write(*acc, pool, stop.token(), &read, &barged));
  advance(n, milliseconds(10));
  const tcp::connection* k = h.net.connection_for(*acc);
  REQUIRE(k != nullptr);
  REQUIRE(k->writable_bytes() == 0u); // the writer waits for room
  // One segment acknowledges 1000 bytes and carries data: the reader and the writer are
  // both woken, the reader first, and its write would take the 1000 bytes of room.
  std::byte data[10]{};
  tcp::segment s;
  s.source_port = 42000;
  s.destination_port = 80;
  s.sequence = tcp::seq{1001};
  s.acknowledgment = tcp::seq{snd + 1000};
  s.flags = tcp::flag::ack | tcp::flag::psh;
  s.window = 8192;
  s.payload = data;
  std::vector<std::byte> seg(tcp::header_length(s) + sizeof data);
  std::memcpy(seg.data() + tcp::header_length(s), data, sizeof data);
  tcp::write(seg, s, addr(99), addr(2));
  const std::size_t before = writes.size();
  last = true; // one suspended writer at a time: the first stops after this write
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::tcp, seg, 42000));
  advance(n, milliseconds(1));
  REQUIRE(read.has_value());
  CHECK_EQ(*read, 10u);
  REQUIRE(writes.size() == before + 1);
  CHECK(writes[before].has_value()); // not canceled: the room was the writer's
  CHECK_EQ(writes[before].value_or(0), 1000u);
  for (auto& w : writes)
    CHECK(w.has_value());
  // The barging write found no room and waits; cancel it.
  stop.request_cancel();
  advance(n, milliseconds(1));
  CHECK(!barged && barged.error() == io::error::canceled);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

namespace {
task<void> accept_all(net::tcp_listener& l, std::vector<net::tcp_stream>* out, io::cancel_token t) {
  for (;;) {
    auto r = co_await l.accept(t);
    if (r)
      out->push_back(std::move(*r));
    else if (r.error() != io::error::connection_aborted)
      co_return;
  }
}
} // namespace

TEST_CASE("netstack-ipv4: as many clients as slots connecting at once are all admitted") {
  sim_network n(24);
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  REQUIRE(l.has_value());
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  std::vector<net::tcp_stream> accepted;
  io::cancel_source stop;
  n.ex.spawn(accept_all(*l, &accepted, stop.token()));
  // All SYNs first (a wave of reconnecting clients), then all the handshakes complete.
  peer.captured.clear();
  for (std::uint16_t i = 0; i < 32; ++i)
    peer.send(syn_frame(h.port.mac(), addr(2), static_cast<std::uint16_t>(41000 + i), 1000));
  advance(n, milliseconds(1));
  std::size_t acked = 0;
  std::vector<std::pair<std::uint16_t, std::uint32_t>> peers; // port, server's next sequence
  for (auto& f : std::vector(peer.captured))
    if (f.size() >= 54 && std::to_integer<std::uint8_t>(f[23]) == ip::proto::tcp) {
      const std::uint16_t port = load_be16(f.data() + 36);
      peers.emplace_back(port, load_be32(f.data() + 38) + 1);
      peer.send(tcp_frame(h.port.mac(), addr(2), port, 1001, peers.back().second, tcp::flag::ack));
      ++acked;
    }
  advance(n, milliseconds(5));
  CHECK_EQ(acked, 32u);
  CHECK_EQ(accepted.size(), 32u);
  CHECK_EQ(h.net.stats().tcp_syn_evicted, 0u);
  CHECK_EQ(h.net.stats().tcp_resets_sent, 0u);

  // They all close and reconnect at once (an HTTP server's per-connection request limit
  // does this): each client's FIN, the server's close (LAST-ACK, its FIN not yet
  // acknowledged), then the new SYNs. Every slot is taken by a connection waiting only on
  // a FIN; each is reclaimed for a new client, and no handshake is evicted.
  for (auto [port, next] : peers)
    peer.send(tcp_frame(h.port.mac(), addr(2), port, 1001, next, tcp::flag::fin | tcp::flag::ack));
  advance(n, milliseconds(1));
  for (auto& s : accepted)
    s.close();
  advance(n, milliseconds(1));
  peer.captured.clear();
  for (std::uint16_t i = 0; i < 32; ++i)
    peer.send(syn_frame(h.port.mac(), addr(2), static_cast<std::uint16_t>(42000 + i), 5000));
  advance(n, milliseconds(1));
  std::size_t synacks = 0;
  for (auto& f : peer.captured)
    if (f.size() >= 54 && std::to_integer<std::uint8_t>(f[23]) == ip::proto::tcp &&
        load_be16(f.data() + 36) >= 42000 &&
        (std::to_integer<std::uint8_t>(f[34 + 13]) & (tcp::flag::syn | tcp::flag::ack)) ==
            (tcp::flag::syn | tcp::flag::ack))
      ++synacks;
  CHECK_EQ(synacks, 32u);
  CHECK_EQ(h.net.stats().tcp_syn_evicted, 0u);
  CHECK_EQ(h.net.connections_in_use(), 32u);
  stop.request_cancel();
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: a SYN waits for a draining connection instead of evicting") {
  sim_network n(25);
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  REQUIRE(l.has_value());
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  // One connection the application has shut down, and whose FIN the peer has answered
  // with its own: TIME-WAIT, but the application has yet to close its stream.
  const std::uint32_t next = handshake(n, peer, h, 43000);
  REQUIRE(next != 0);
  io::result<net::tcp_stream> r = std::unexpected(io::error::io_failure);
  REQUIRE(n.run(accept_one(*l, &r), seconds(1)));
  REQUIRE(r.has_value());
  REQUIRE(r->shutdown_write().has_value());
  advance(n, milliseconds(1));
  peer.send(
      tcp_frame(h.port.mac(), addr(2), 43000, 1001, next + 1, tcp::flag::fin | tcp::flag::ack));
  advance(n, milliseconds(1));
  // Half-open connections fill the other slots; one more SYN finds no slot.
  for (std::uint16_t i = 0; i < 32; ++i)
    peer.send(syn_frame(h.port.mac(), addr(2), static_cast<std::uint16_t>(44000 + i), 1000));
  advance(n, milliseconds(1));
  CHECK_EQ(h.net.connections_in_use(), 32u);
  CHECK_EQ(h.net.stats().tcp_syn_dropped, 1u); // dropped, to be retransmitted
  CHECK_EQ(h.net.stats().tcp_syn_evicted, 0u); // no handshake was reset for it
  // Once the application closes, the slot goes to the next SYN.
  r->close();
  advance(n, milliseconds(1));
  peer.captured.clear();
  peer.send(syn_frame(h.port.mac(), addr(2), 44031, 1000)); // the retransmission
  advance(n, milliseconds(1));
  CHECK_EQ(h.net.stats().tcp_syn_dropped, 1u);
  CHECK_EQ(h.net.stats().tcp_syn_evicted, 0u);
  bool answered = false;
  for (auto& f : peer.captured)
    answered |= f.size() >= 54 && std::to_integer<std::uint8_t>(f[23]) == ip::proto::tcp &&
                load_be16(f.data() + 36) == 44031;
  CHECK(answered);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

namespace {
struct manual_clock {
  instant t{1'000'000'000};
  instant now() const noexcept { return t; }
};
} // namespace

TEST_CASE("netstack-ipv4: frames waiting on evicted ARP resolutions are released") {
  manual_clock clock;
  fixed_buffer_pool<2048, 64> tx, rx;
  std::vector<std::byte> mem(net::stack::tcp_memory_needed());
  net::stack_config cfg{.secret = random::key{5, 6}};
  cfg.mac = io::mac_address{{0x02, 0, 0, 0, 0, 0x02}};
  cfg.ip = {addr(2), 24, {}};
  net::stack st(cfg, time::clock_ref(clock), tx, mem);
  capture_sink out;
  st.attach(&capture_sink::transmit, &out, {});
  // Echo requests from 40 addresses nobody answers ARP for: each reply is parked, and the
  // 16-entry neighbor cache evicts resolutions to make room for newer ones.
  for (std::uint8_t i = 0; i < 40; ++i) {
    std::vector<std::byte> echo(8 + 32);
    echo[0] = std::byte{8};
    store_be16(echo.data() + 2, ip::checksum(echo));
    auto f = ipv4_frame(cfg.mac, addr(2), ip::proto::icmp, echo);
    store_be32(f.data() + 14 + 12, addr(static_cast<std::uint8_t>(100 + i)).value);
    store_be16(f.data() + 14 + 10, 0);
    store_be16(f.data() + 14 + 10, ip::checksum(std::span(f).subspan(14, 20)));
    auto l = rx.try_acquire();
    std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    st.input(std::move(l));
    st.poll();
  }
  CHECK(st.stats().arp_pending_dropped > 0u);
  // Once every resolution has given up, no frame is left holding a buffer.
  for (int s = 0; s < 10; ++s) {
    clock.t = clock.t + seconds(1);
    st.poll();
  }
  out.frames.clear();
  CHECK_EQ(tx.available(), 64u);
}

TEST_CASE("netstack-ipv4: TTL and Diffserv are configurable; no TCP to broadcast or multicast") {
  fixed_clock clock;
  fixed_buffer_pool<2048, 8> tx, rx;
  std::vector<std::byte> mem(net::stack::tcp_memory_needed());
  net::stack_config cfg{.secret = random::key{3, 4}};
  cfg.mac = io::mac_address{{0x02, 0, 0, 0, 0, 0x02}};
  cfg.ip = {addr(2), 24, {}};
  cfg.ttl = 17;
  cfg.tos = 0x28; // DSCP AF11
  net::stack st(cfg, time::clock_ref(clock), tx, mem);
  capture_sink out;
  st.attach(&capture_sink::transmit, &out, {});
  auto feed = [&](const std::vector<std::byte>& f) {
    auto l = rx.try_acquire();
    std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    st.input(std::move(l), false);
  };
  feed(arp_reply_to(cfg.mac, addr(2)));
  feed(syn_frame(cfg.mac, addr(2), 4000, 1)); // to a closed port: answered with a RST
  REQUIRE(!out.frames.empty());
  const auto& rst = out.frames.back();
  REQUIRE(std::to_integer<int>(rst[23]) == ip::proto::tcp);
  CHECK_EQ(std::to_integer<int>(rst[14 + 1]), 0x28);
  CHECK_EQ(std::to_integer<int>(rst[14 + 8]), 17);
  for (io::ipv4_address bad : {io::ipv4_address::from_octets(224, 0, 0, 251),
                               io::ipv4_address::from_octets(255, 255, 255, 255),
                               io::ipv4_address::from_octets(10, 0, 0, 255)}) {
    auto a = st.tcp_connect({bad, 80});
    REQUIRE(a.await_ready());
    auto r = a.await_resume();
    REQUIRE(!r.has_value());
    CHECK(r.error() == io::error::invalid_argument);
  }
  CHECK_EQ(st.connections_in_use(), 0u);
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
