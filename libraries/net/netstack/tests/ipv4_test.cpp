// Stack-level tests for the IPv4 layer added in phase 6b: option handling, fragment
// reassembly, ICMP error generation and delivery, IGMPv2 timers and leave, and ongoing ARP
// address defense. A raw peer on the simulated segment crafts frames and captures replies.
//
// Sections, in order (each opens with a "// --- " banner): fragments and reassembly; ICMP
// errors to sockets and connections; path MTU; IGMP and address defence; SYN eviction,
// offload, accept backlogs and connection slots; configuration; RFC 791, 792 and 1122
// rows; RFC 9293 3.9 rows; ARP and address conflicts; IGMP; ICMP replies, broadcast forms
// and redirects. `tools/check.py list "netstack-ipv4: <words>"` finds a case by name.
#include "sim_network.hpp"

#include <cstring>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/detail/stack_internal.hpp>
#include <vtr/random/siphash.hpp>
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
                                    int seed, std::uint16_t sport = 4000) {
  std::vector<std::byte> d(udp::header_size + n);
  for (std::size_t i = 0; i < n; ++i)
    d[udp::header_size + i] =
        static_cast<std::byte>((i * 13 + static_cast<std::size_t>(seed)) & 0xff);
  udp::finish(d, sport, dport, addr(99), dst);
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

// --- UDP demultiplexing ----------------------------------------------------------------

TEST_CASE("netstack-ipv4: a connected UDP socket takes its peer's datagrams ahead of an "
          "unconnected one on the port; others go to that one, or draw port unreachable") {
  sim_network n(14);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  auto conn = h.net.udp_connect({addr(99), 4000}, 5000);
  REQUIRE(conn.has_value());
  CHECK(conn->remote_endpoint() == io::ipv4_endpoint{addr(99), 4000});
  CHECK(conn->local_endpoint() == io::ipv4_endpoint{addr(2), 5000});
  // Alone on the port, it refuses another source: port unreachable.
  peer.send(
      ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, udp_datagram(addr(2), 5000, 10, 1, 4001)));
  advance(n, milliseconds(1));
  CHECK_EQ(h.net.stats().udp_no_port, 1u);
  CHECK_EQ(peer.count(ethernet::type_ipv4, ip::proto::icmp, ip::icmp::dest_unreachable), 1u);
  // Beside an unconnected socket: each gets its own.
  auto any = h.net.udp_bind(5000);
  REQUIRE(any.has_value());
  CHECK(any->remote_endpoint() == io::ipv4_endpoint{});
  fixed_buffer_pool<2048, 4> rx;
  std::vector<std::byte> got_conn, got_any;
  n.ex.spawn(receive_one(*conn, rx, &got_conn));
  n.ex.spawn(receive_one(*any, rx, &got_any));
  peer.send(
      ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, udp_datagram(addr(2), 5000, 20, 2, 4001)));
  peer.send(
      ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, udp_datagram(addr(2), 5000, 30, 3, 4000)));
  advance(n, milliseconds(1));
  CHECK_EQ(got_conn.size(), 30u);
  CHECK_EQ(got_any.size(), 20u);
  CHECK_EQ(h.net.stats().udp_no_port, 1u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: UDP sockets share a port only with different peers; an ephemeral "
          "port for a peer") {
  sim_network n(15);
  auto& h = n.add_host(2);
  auto a = h.net.udp_bind(6000);
  REQUIRE(a.has_value());
  CHECK(h.net.udp_bind(6000).error() == io::error::address_in_use);
  auto b = h.net.udp_connect({addr(99), 53}, 6000);
  REQUIRE(b.has_value());
  CHECK(h.net.udp_connect({addr(99), 53}, 6000).error() == io::error::address_in_use);
  auto c = h.net.udp_connect({addr(98), 53}, 6000);
  REQUIRE(c.has_value());
  auto d = h.net.udp_connect({addr(99), 53});
  REQUIRE(d.has_value());
  CHECK(d->local_endpoint().port() >= 49152);
  CHECK(d->remote_endpoint() == io::ipv4_endpoint{addr(99), 53});
  // A closed socket's port and peer are free again.
  b->close();
  CHECK(h.net.udp_connect({addr(99), 53}, 6000).has_value());
  // RFC 6056 algorithm 3: the search starts at a keyed hash of the peer, so ports to
  // different peers are not consecutive, as a counter alone would make them.
  auto e = h.net.udp_connect({addr(97), 123});
  REQUIRE(e.has_value());
  CHECK(e->local_endpoint().port() != d->local_endpoint().port() + 1);
}

TEST_CASE("netstack-ipv4: an ICMP error goes to the UDP socket whose datagram it quotes") {
  sim_network n(16);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  auto any = h.net.udp_bind(5353);
  auto conn = h.net.udp_connect({addr(99), 9}, 5353);
  REQUIRE(any.has_value());
  REQUIRE(conn.has_value());
  auto unreachable_quoting = [&](std::uint16_t dport) {
    std::vector<std::byte> body(8 + 28);
    body[0] = std::byte{ip::icmp::dest_unreachable};
    body[1] = std::byte{ip::icmp::port_unreachable};
    auto q = std::span(body).subspan(8);
    q[0] = std::byte{0x45};
    store_be16(q.data() + 2, 28);
    q[8] = std::byte{64};
    q[9] = std::byte{ip::proto::udp};
    store_be32(q.data() + 12, addr(2).value);
    store_be32(q.data() + 16, addr(99).value);
    store_be16(q.data() + 20, 5353);
    store_be16(q.data() + 22, dport);
    store_be16(q.data() + 24, 8);
    store_be16(body.data() + 2, ip::checksum(body));
    peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, body));
    advance(n, milliseconds(1));
  };
  unreachable_quoting(9);
  CHECK(conn->take_error().has_value());
  CHECK(!any->take_error().has_value());
  unreachable_quoting(10);
  CHECK(!conn->take_error().has_value());
  auto e = any->take_error();
  REQUIRE(e.has_value());
  CHECK(e->destination == io::ipv4_endpoint{addr(99), 10});
}

// --- fragments and reassembly ------------------------------------------------------------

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

TEST_CASE("netstack-ipv4: fragments are dropped and counted while the reassembly pool is empty") {
  fixed_buffer_pool<4096, 1> reasm; // outlives the stack
  sim_network n(13);
  auto& h = n.add_host(2);
  h.net.enable_reassembly(reasm);
  fixed_buffer_pool<4096, 4> rx;
  auto sock = h.net.udp_bind(5000);
  REQUIRE(sock.has_value());
  raw_peer peer(n.seg);
  const auto dgram = udp_datagram(addr(2), 5000, 2000, 1);
  const std::span<const std::byte> d(dgram);
  auto send_both = [&](std::uint16_t id) {
    peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, d.first(1480), id, 0, true));
    peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, d.subspan(1480), id, 185, false));
  };
  std::vector<std::byte> got;
  n.ex.spawn(receive_one(*sock, rx, &got));
  {
    vtr::lease held = reasm.try_acquire(); // the only reassembly buffer
    REQUIRE(!held.empty());
    send_both(7);
    advance(n, milliseconds(10));
    CHECK(got.empty());
    CHECK_EQ(h.net.stats().fragments_dropped, 2u);
    CHECK_EQ(h.net.stats().reassembled, 0u);
  }
  // With the buffer back, the next datagram is reassembled.
  send_both(8);
  REQUIRE(n.run_until([&] { return !got.empty(); }, seconds(2)));
  CHECK_EQ(got.size(), 2000u);
  CHECK_EQ(h.net.stats().reassembled, 1u);
}

namespace {
task<void> receive_n(net::udp_socket& s, buffer_pool& pool, int n, int* got) {
  for (int i = 0; i < n; ++i) {
    auto r = co_await s.receive_from(pool.try_acquire());
    if (!r.status)
      co_return;
    ++*got;
  }
}
} // namespace

TEST_CASE("netstack-ipv4: a full UDP receive queue drops and counts; it takes datagrams again") {
  sim_network n(14);
  auto& h = n.add_host(2);
  fixed_buffer_pool<2048, 4> rx;
  auto sock = h.net.udp_bind(5000);
  REQUIRE(sock.has_value());
  raw_peer peer(n.seg);
  auto send = [&](std::uint16_t i) {
    const auto dgram = udp_datagram(addr(2), 5000, 100, i);
    peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, dgram, i, 0, false));
  };
  // Nobody reads: the queue (net::detail::udp_queue, 8) fills, the rest are dropped.
  for (std::uint16_t i = 0; i < net::detail::udp_queue + 3; ++i)
    send(i);
  advance(n, milliseconds(10));
  CHECK_EQ(h.net.stats().udp_queue_drops, 3u);
  int got = 0;
  n.ex.spawn(receive_n(*sock, rx, static_cast<int>(net::detail::udp_queue) + 1, &got));
  advance(n, milliseconds(10));
  CHECK_EQ(got, static_cast<int>(net::detail::udp_queue)); // the queued ones
  send(100);
  advance(n, milliseconds(10));
  CHECK_EQ(got, static_cast<int>(net::detail::udp_queue) + 1); // room again
  CHECK_EQ(h.net.stats().udp_queue_drops, 3u);
}

namespace {
// The IP datagram of `proto` the host sent to the peer in fragments, put back together
// from the captured frames (empty if a piece is missing); checks each fragment's header.
std::vector<std::byte> reassemble_sent(const raw_peer& p, std::uint8_t proto,
                                       std::size_t* fragments = nullptr) {
  std::vector<std::byte> out;
  std::vector<bool> have;
  std::size_t total = 0, n = 0;
  int id = -1;
  for (auto& f : p.captured) {
    if (f.size() < 34 || load_be16(f.data() + 12) != ethernet::type_ipv4 ||
        std::to_integer<std::uint8_t>(f[23]) != proto)
      continue;
    const std::uint16_t flags = load_be16(f.data() + 20);
    CHECK((flags & 0x4000) == 0); // DF clear on a fragment
    if (id < 0)
      id = load_be16(f.data() + 18);
    CHECK_EQ(load_be16(f.data() + 18), static_cast<std::uint16_t>(id));
    const std::size_t off = std::size_t{flags & 0x1fffu} * 8;
    const std::size_t len = load_be16(f.data() + 16) - 20u;
    CHECK(len % 8 == 0 || !(flags & 0x2000)); // only the last is not a multiple of 8
    if (out.size() < off + len) {
      out.resize(off + len);
      have.resize(off + len);
    }
    std::memcpy(out.data() + off, f.data() + 34, len);
    for (std::size_t i = off; i < off + len; ++i)
      have[i] = true;
    if (!(flags & 0x2000))
      total = off + len;
    ++n;
  }
  if (fragments)
    *fragments = n;
  if (total == 0 || out.size() != total || std::find(have.begin(), have.end(), false) != have.end())
    return {};
  return out;
}
// Lowers the host's path MTU to the peer to 576 by an ICMP "fragmentation needed" about a
// UDP datagram from its port 5353 (which must be bound: UDP errors need no window check).
void lower_path_to_peer(sim_network& n, raw_peer& peer, net::testing::sim_host& h) {
  std::vector<std::byte> body(8 + 28);
  body[0] = std::byte{ip::icmp::dest_unreachable};
  body[1] = std::byte{ip::icmp::fragmentation_needed};
  store_be16(body.data() + 6, 300);
  auto q = std::span(body).subspan(8);
  q[0] = std::byte{0x45};
  store_be16(q.data() + 2, 1500);
  store_be16(q.data() + 6, 0x4000);
  q[8] = std::byte{64};
  q[9] = std::byte{ip::proto::udp};
  store_be32(q.data() + 12, addr(2).value);
  store_be32(q.data() + 16, addr(99).value);
  store_be16(q.data() + 20, 5353);
  store_be16(q.data() + 22, 9);
  store_be16(body.data() + 2, ip::checksum(body));
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, body));
  advance(n, milliseconds(1));
}
} // namespace

TEST_CASE("netstack-ipv4: an echo request larger than the path gets its whole reply, in "
          "fragments (RFC 1122 3.2.2.6)") {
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
  std::size_t frags = 0;
  auto reply = reassemble_sent(peer, ip::proto::icmp, &frags);
  CHECK_EQ(frags, 3u); // 1480 + 1480 + 48
  CHECK(reply == [&] {
    auto r = echo;
    r[0] = std::byte{ip::icmp::echo_reply};
    store_be16(r.data() + 2, 0);
    store_be16(r.data() + 2, ip::checksum(r));
    return r;
  }());
  // Over a path learned at 576: 552-byte pieces.
  auto u = h.net.udp_bind(5353);
  REQUIRE(u.has_value());
  lower_path_to_peer(n, peer, h);
  REQUIRE(h.net.path_mtu(addr(99)) == 576);
  peer.captured.clear();
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, d.first(1480), 10, 0, true));
  peer.send(
      ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, d.subspan(1480, 1480), 10, 185, true));
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, d.subspan(2960), 10, 370, false));
  advance(n, milliseconds(5));
  // A request that came whole (1000 bytes) but does not fit the path back: in pieces too.
  {
    std::vector<std::byte> small(echo.begin(), echo.begin() + 1000);
    store_be16(small.data() + 2, 0);
    store_be16(small.data() + 2, ip::checksum(small));
    peer.captured.clear();
    peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, small, 11));
    advance(n, milliseconds(5));
    std::size_t k = 0;
    CHECK_EQ(reassemble_sent(peer, ip::proto::icmp, &k).size(), 1000u);
    CHECK_EQ(k, 2u);
  }
  peer.captured.clear();
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, d.first(1480), 12, 0, true));
  peer.send(
      ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, d.subspan(1480, 1480), 12, 185, true));
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, d.subspan(2960), 12, 370, false));
  advance(n, milliseconds(5));
  reply = reassemble_sent(peer, ip::proto::icmp, &frags);
  CHECK_EQ(frags, 6u); // 5 x 552 + 248
  REQUIRE(reply.size() == echo.size());
  CHECK(reply[0] == std::byte{ip::icmp::echo_reply});
  CHECK_EQ(ip::checksum(reply), 0u);
  CHECK_EQ(load_be16(reply.data() + 4), 0x1234u);
  CHECK_EQ(load_be16(reply.data() + 6), 7u);
  CHECK(std::memcmp(reply.data() + 8, echo.data() + 8, echo.size() - 8) == 0);
  CHECK_EQ(h.net.stats().datagrams_fragmented, 4u); // 3008 at 1500; 3008, 1000, 3008 at 576
  CHECK_EQ(h.net.stats().fragments_sent, 17u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: overlapping fragments discard the datagram") {
  fixed_buffer_pool<4096, 2> reasm; // outlives the stack
  sim_network n(12);
  auto& h = n.add_host(2);
  h.net.enable_reassembly(reasm);
  auto sock = h.net.udp_bind(5000);
  raw_peer peer(n.seg);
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
  CHECK_EQ(reasm.available(), 2u); // its buffer is free at once, not at the timeout
}

TEST_CASE("netstack-ipv4: a reassembly timeout sends time exceeded only if fragment zero came") {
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
  // Fragment zero only: after the timeout the datagram is dropped and the source told
  // (ICMP time exceeded, code 1).
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, d.first(1008), 9, 0, true));
  advance(n, seconds(29));
  CHECK_EQ(h.net.stats().reassembly_timeouts, 0u); // 30 s
  advance(n, seconds(2));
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

TEST_CASE("netstack-ipv4: no ICMP error is sent about an ICMP error (RFC 1122 3.2.2)") {
  // The one path where the stack could: a fragmented ICMP message whose reassembly times
  // out. For an echo request it sends time exceeded; for an ICMP error, nothing.
  fixed_buffer_pool<4096, 2> reasm; // outlives the stack
  sim_network n(46);
  auto& h = n.add_host(2);
  h.net.enable_reassembly(reasm);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  for (std::uint8_t type : {ip::icmp::echo_request, ip::icmp::dest_unreachable}) {
    std::vector<std::byte> body(1008);
    body[0] = std::byte{type};
    peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, body,
                         static_cast<std::uint16_t>(20 + type), 0, true));
    advance(n, seconds(31));
  }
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

// --- ICMP errors to sockets and connections ----------------------------------------------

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

TEST_CASE("netstack-ipv4: ICMP errors are rate limited: a burst of 10, then 10 per second") {
  sim_network n(17);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  const auto dgram = udp_datagram(addr(2), 9, 4, 6);
  auto burst = [&](int count, std::uint16_t first_id) {
    for (int i = 0; i < count; ++i)
      peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, dgram,
                           static_cast<std::uint16_t>(first_id + i)));
    advance(n, milliseconds(5));
  };
  burst(40, 1);
  CHECK_EQ(h.net.stats().icmp_errors_sent, 10u); // the burst
  CHECK_EQ(h.net.stats().icmp_errors_rate_limited, 30u);
  advance(n, seconds(1)); // refills 10 per second
  burst(40, 100);
  CHECK_EQ(h.net.stats().icmp_errors_sent, 20u);
  CHECK_EQ(h.net.stats().icmp_errors_rate_limited, 60u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
  CHECK_EQ(peer.count(ethernet::type_ipv4, ip::proto::icmp, ip::icmp::dest_unreachable), 20u);
}

TEST_CASE("netstack-ipv4: a datagram for an unknown protocol gets protocol unreachable") {
  sim_network n(17);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  const std::byte junk[8]{};
  peer.send(ipv4_frame(h.port.mac(), addr(2), 99, junk, 100));
  advance(n, milliseconds(5));
  CHECK_EQ(h.net.stats().unknown_protocol, 1u);
  CHECK_EQ(h.net.stats().icmp_errors_sent, 1u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
  REQUIRE(peer.count(ethernet::type_ipv4, ip::proto::icmp, ip::icmp::dest_unreachable) == 1u);
  for (const auto& f : peer.captured)
    if (f.size() >= 36 && std::to_integer<int>(f[23]) == ip::proto::icmp)
      CHECK_EQ(std::to_integer<int>(f[35]), 2); // code 2: protocol unreachable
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

namespace {
// --- Path MTU (RFC 1191, RFC 4821) ----------------------------------------------------------
// A router joining 10.0.0.0/24 and 10.0.1.0/24 (gateway .254 on each) on the shared segment.
// Datagrams longer than `mtu` are not forwarded: with `icmp`, the source gets "fragmentation
// needed" with next-hop MTU `reported` (0 is a router older than RFC 1191); without it the
// path is a black hole. Hosts' MACs are 02:00:00:00:00:<last octet>.
const io::mac_address router_mac{{0x02, 0, 0, 0, 0, 0xfe}};
io::ipv4_address far(std::uint8_t d) { return io::ipv4_address::from_octets(10, 0, 1, d); }

struct router {
  sim::packet_port port;
  fixed_buffer_pool<2048, 64> pool;
  std::uint16_t mtu, reported;
  bool icmp;
  std::uint64_t forwarded = 0, dropped = 0, icmp_sent = 0;
  std::uint16_t largest_forwarded = 0; // since reset_largest()
  // An AQM that marks every `mark_every`th ECN-capable packet CE (RFC 3168 5); 0: never.
  std::uint32_t mark_every = 0;
  std::uint64_t ect_seen = 0, not_ect_tcp = 0, marked = 0;
  io::cancel_source stop;
  sim_network* n;
  router(sim_network& net, std::uint16_t m, bool i)
      : port(net.seg, router_mac), mtu(m), reported(m), icmp(i), n(&net) {
    net.ex.spawn(route(*this));
  }
  router(const router&) = delete;
  router& operator=(const router&) = delete;
  ~router() {
    stop.request_cancel();
    advance(*n, milliseconds(1));
  }
  static task<void> route(router& r) {
    while (!r.stop.requested()) {
      auto f = co_await r.port.receive(r.pool.try_acquire(), r.stop.token());
      if (!f.status)
        co_return;
      r.on_frame(f.buffer.bytes());
    }
  }

  static io::mac_address mac_of(io::ipv4_address a) {
    return {{0x02, 0, 0, 0, 0, static_cast<std::uint8_t>(a.value & 0xff)}};
  }
  static io::ipv4_address gateway_for(io::ipv4_address a) { return {(a.value & ~0xffu) | 254}; }
  void send(std::span<const std::byte> f) {
    auto l = pool.try_acquire();
    std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    (void)port.try_transmit(std::move(l));
  }
  void on_frame(std::span<const std::byte> f) {
    auto eh = ethernet::parse(f);
    if (!eh || eh->source == router_mac)
      return;
    if (eh->type == ethernet::type_arp) {
      auto a = ethernet::parse_arp(f.subspan(ethernet::header_size));
      if (!a || a->op != ethernet::arp_op::request || (a->target_ip.value & 0xff) != 254)
        return;
      std::vector<std::byte> r(60);
      ethernet::write(r, {a->sender_mac, router_mac, ethernet::type_arp});
      ethernet::write_arp(
          std::span(r).subspan(ethernet::header_size),
          {ethernet::arp_op::reply, router_mac, a->target_ip, a->sender_mac, a->sender_ip});
      send(r);
      return;
    }
    if (eh->type != ethernet::type_ipv4 || eh->destination != router_mac || f.size() < 34)
      return;
    auto ipb = f.subspan(ethernet::header_size);
    const std::size_t ihl = (std::to_integer<std::size_t>(ipb[0]) & 0xf) * 4;
    const std::uint16_t len = load_be16(ipb.data() + 2);
    const io::ipv4_address src{load_be32(ipb.data() + 12)}, dst{load_be32(ipb.data() + 16)};
    if (len > mtu) {
      ++dropped;
      if (icmp && (load_be16(ipb.data() + 6) & 0x4000) != 0) { // DF
        std::vector<std::byte> body(8 + ihl + 8);
        body[0] = std::byte{ip::icmp::dest_unreachable};
        body[1] = std::byte{ip::icmp::fragmentation_needed};
        store_be16(body.data() + 6, reported);
        std::memcpy(body.data() + 8, ipb.data(), ihl + 8);
        store_be16(body.data() + 2, ip::checksum(body));
        send(icmp_frame(src, body));
        ++icmp_sent;
      }
      return;
    }
    std::vector<std::byte> out(f.begin(), f.begin() + ethernet::header_size + len);
    ethernet::write(out, {mac_of(dst), router_mac, ethernet::type_ipv4});
    auto h = std::span(out).subspan(ethernet::header_size, ihl);
    h[8] = std::byte(std::to_integer<std::uint8_t>(h[8]) - 1); // TTL
    const auto tos = std::to_integer<std::uint8_t>(h[1]);
    if ((tos & 3) == 1 || (tos & 3) == 2) {
      if (mark_every && ++ect_seen % mark_every == 0) {
        h[1] = std::byte(static_cast<std::uint8_t>(tos | 3)); // CE
        ++marked;
      }
    } else if (std::to_integer<std::uint8_t>(h[9]) == ip::proto::tcp) {
      ++not_ect_tcp;
    }
    store_be16(h.data() + 10, 0);
    store_be16(h.data() + 10, ip::checksum(h));
    send(out);
    ++forwarded;
    largest_forwarded = std::max(largest_forwarded, len);
  }
  // An ICMP message from the gateway on `to`'s side.
  std::vector<std::byte> icmp_frame(io::ipv4_address to, std::span<const std::byte> body) const {
    std::vector<std::byte> f(14 + 20 + body.size());
    ethernet::write(f, {mac_of(to), router_mac, ethernet::type_ipv4});
    auto ipb = std::span(f).subspan(14);
    ipb[0] = std::byte{0x45};
    store_be16(ipb.data() + 2, static_cast<std::uint16_t>(20 + body.size()));
    ipb[8] = std::byte{64};
    ipb[9] = std::byte{ip::proto::icmp};
    store_be32(ipb.data() + 12, gateway_for(to).value);
    store_be32(ipb.data() + 16, to.value);
    store_be16(ipb.data() + 10, ip::checksum(ipb.first(20)));
    std::memcpy(ipb.data() + 20, body.data(), body.size());
    return f;
  }
};

// Host 10.0.0.1 (index 0) and host 10.0.1.2 (index 1), each behind the router.
void add_routed_hosts(sim_network& n) {
  n.add_host(1, ip::interface_config{addr(1), 24, addr(254)});
  n.add_host(2, ip::interface_config{far(2), 24, far(254)});
}

task<void> accept_into(net::tcp_listener& l, net::tcp_stream* out) {
  auto s = co_await l.accept();
  if (s)
    *out = std::move(*s);
}
task<void> connect_into(net::stack& st, io::ipv4_endpoint to, net::tcp_stream* out) {
  auto s = co_await st.tcp_connect(to);
  if (s)
    *out = std::move(*s);
}
task<void> write_bytes(net::tcp_stream& s, std::size_t total) {
  fixed_buffer_pool<2048, 16> pool;
  for (std::size_t sent = 0; sent < total;) {
    auto buf = pool.try_acquire();
    buf.append(static_cast<std::uint32_t>(std::min<std::size_t>(1400, total - sent)));
    auto w = co_await io::write_all(s, std::move(buf));
    if (!w.status)
      co_return;
    sent += *w.status;
  }
}
task<void> read_bytes(net::tcp_stream& s, std::size_t total, std::size_t* got) {
  fixed_buffer_pool<2048, 16> pool;
  while (*got < total) {
    auto r = co_await s.read(pool.try_acquire());
    if (!r.status || *r.status == 0)
      co_return;
    *got += *r.status;
  }
}
task<void> send_sized(net::udp_socket& s, buffer_pool& pool, std::uint32_t size,
                      io::ipv4_endpoint to, io::result<std::size_t>* out) {
  auto b = pool.try_acquire();
  b.append(size);
  auto r = co_await s.send_to(std::move(b), to);
  *out = r.status;
}
// Connects host 0 to host 1 port 80 through the router.
task<void> open_pair(sim_network& n, net::tcp_stream* client, net::tcp_stream* server) {
  auto l = n.hosts[1]->net.tcp_listen(80);
  co_await when_all(accept_into(*l, server), connect_into(n.hosts[0]->net, {far(2), 80}, client));
}
// Sends `total` bytes from client to server; `got` counts what arrived.
task<void> push(net::tcp_stream& client, net::tcp_stream& server, std::size_t total,
                std::size_t* got) {
  co_await when_all(write_bytes(client, total), read_bytes(server, total, got));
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
  REQUIRE(s.has_value());
  r.send(frag_needed_quoting(r, {addr(1), 5353}, {far(2), 9}, ip::proto::udp, 0));
  advance(n, milliseconds(10));
  CHECK_EQ(a.path_mtu(far(2)), 576);
  CHECK_EQ(a.stats().path_mtu_clamped, 1u);
  auto e = s->take_error();
  REQUIRE(e.has_value());
  CHECK_EQ(e->code, ip::icmp::fragmentation_needed);
  CHECK_EQ(e->mtu, 576);
  // With dont_fragment, a datagram over the path MTU is refused (DF is set; it would be
  // dropped on the way); without, it goes in fragments.
  fixed_buffer_pool<2048, 4> pool;
  io::result<std::size_t> big{0}, small{0}, fragmented{0};
  s->set_dont_fragment(true);
  REQUIRE(n.run(send_sized(*s, pool, 1000, {far(2), 9}, &big), seconds(1)));
  REQUIRE(n.run(send_sized(*s, pool, 500, {far(2), 9}, &small), seconds(1)));
  CHECK(!big.has_value() && big.error() == io::error::message_too_long);
  CHECK(small.has_value());
  CHECK_EQ(a.stats().datagrams_fragmented, 0u);
  s->set_dont_fragment(false);
  REQUIRE(n.run(send_sized(*s, pool, 1000, {far(2), 9}, &fragmented), seconds(1)));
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
  REQUIRE(tx.has_value());
  REQUIRE(rx.has_value());
  fixed_buffer_pool<4096, 4> pool;
  std::vector<std::byte> got;
  n.ex.spawn(receive_one(*rx, pool, &got));
  vtr::lease l = pool.try_acquire();
  auto w = l.append(3000);
  for (std::size_t i = 0; i < w.size(); ++i)
    w[i] = static_cast<std::byte>(i * 31 + 7);
  const std::vector<std::byte> sent(w.begin(), w.end());
  auto r = tx->send_to(std::move(l), {addr(2), 7001}); // completes at once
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

// --- IGMP and address defence ------------------------------------------------------------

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

// --- SYN eviction, offload, accept backlogs and connection slots -------------------------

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
  n.syn_cookies = false; // eviction alone (decision 0022)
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
  static io::result<void> transmit(void* ctx, vtr::lease f, std::uint32_t) noexcept {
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
  std::vector<std::byte> mem(net::sized_stack<>::tcp_memory_needed());
  net::stack_config cfg{.secret = random::key{3, 4}};
  cfg.mac = io::mac_address{{0x02, 0, 0, 0, 0, 0x02}};
  cfg.ip = {addr(2), 24, {}};
  net::sized_stack<> st(cfg, time::clock_ref(clock), tx, mem);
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
struct holding_sink { // keeps the frames, so the transmit pool runs dry
  std::vector<vtr::lease> frames;
  int refuse_after = -1; // the device refuses frames past this many (-1: never)
  static io::result<void> transmit(void* ctx, vtr::lease f, std::uint32_t) noexcept {
    auto* s = static_cast<holding_sink*>(ctx);
    if (s->refuse_after >= 0 && static_cast<int>(s->frames.size()) >= s->refuse_after)
      return std::unexpected(io::error::no_buffer_space);
    s->frames.push_back(std::move(f));
    return {};
  }
};
} // namespace

TEST_CASE("netstack-ipv4: a fragmented datagram short of frames fails whole; fragments carry "
          "the full UDP checksum even with offload") {
  fixed_clock clock;
  fixed_buffer_pool<2048, 3> tx;
  fixed_buffer_pool<4096, 2> app;
  std::vector<std::byte> mem(net::sized_stack<>::tcp_memory_needed());
  net::stack_config cfg{.secret = random::key{3, 4}};
  cfg.mac = io::mac_address{{0x02, 0, 0, 0, 0, 0x02}};
  cfg.ip = {addr(2), 24, {}};
  cfg.tos = 0x20;
  net::sized_stack<> st(cfg, time::clock_ref(clock), tx, mem);
  holding_sink out;
  io::packet_capabilities caps;
  caps.tx_checksum_offload = true; // a device cannot complete a fragmented datagram's sum
  caps.mtu = 9000;                 // jumbo: more than a frame holds, so 1500 is used
  st.attach(&holding_sink::transmit, &out, caps);
  CHECK_EQ(st.path_mtu(addr(99)), 1500);
  {
    fixed_buffer_pool<2048, 1> rx;
    auto l = rx.try_acquire();
    const auto arp = arp_reply_to(cfg.mac, addr(2));
    std::memcpy(l.append(static_cast<std::uint32_t>(arp.size())).data(), arp.data(), arp.size());
    st.input(std::move(l), false);
  }
  auto s = st.udp_bind(7000);
  REQUIRE(s.has_value());
  s->set_ttl(9);
  auto send = [&](std::uint32_t n) {
    auto l = app.try_acquire();
    auto w = l.append(n);
    for (std::size_t i = 0; i < n; ++i)
      w[i] = static_cast<std::byte>(i * 5 + 1);
    return s->send_to(std::move(l), {addr(99), 9}).result.status;
  };
  // 2000 bytes: two fragments, three frames free.
  REQUIRE(send(2000).has_value());
  REQUIRE(out.frames.size() == 2u);
  {
    std::vector<std::byte> d(2008);
    for (auto& f : out.frames) {
      const auto b = f.bytes();
      CHECK_EQ(std::to_integer<int>(b[14 + 1]), 0x20); // the configured TOS
      CHECK_EQ(std::to_integer<int>(b[14 + 8]), 9);    // the socket's TTL
      const std::size_t off = std::size_t{load_be16(b.data() + 20) & 0x1fffu} * 8;
      const std::size_t len = load_be16(b.data() + 16) - 20u;
      std::memcpy(d.data() + off, b.data() + 34, len);
    }
    CHECK(udp::parse(d, addr(2), addr(99), true).has_value()); // the whole sum, verified
  }
  // 3000 bytes: three fragments, one frame left: refused, counted.
  auto r = send(3000);
  CHECK(!r.has_value() && r.error() == io::error::no_buffer_space);
  CHECK_EQ(st.stats().fragmentation_failures, 1u);
  CHECK_EQ(st.stats().datagrams_fragmented, 2u);
  // Frames free, but the device refuses the second fragment: refused too.
  out.frames.clear();
  out.refuse_after = 1;
  r = send(2000);
  CHECK(!r.has_value() && r.error() == io::error::no_buffer_space);
  CHECK_EQ(st.stats().fragmentation_failures, 2u);
  out.refuse_after = -1;
  out.frames.clear();
  // Past the IPv4 limit (65507 bytes of data): refused before any frame is taken.
  auto big_pool = std::make_unique<fixed_buffer_pool<65536, 1>>();
  auto big = big_pool->try_acquire();
  big.append(65508);
  r = s->send_to(std::move(big), {addr(99), 9}).result.status;
  CHECK(!r.has_value() && r.error() == io::error::message_too_long);
  CHECK_EQ(st.stats().datagrams_fragmented, 3u);
}

namespace {
std::vector<std::byte> tcp_frame(io::mac_address to_mac, io::ipv4_address to, std::uint16_t sport,
                                 std::uint32_t seq, std::uint32_t ack, std::uint8_t flags,
                                 std::uint16_t window = 8192) {
  tcp::segment s;
  s.source_port = sport;
  s.destination_port = 80;
  s.sequence = tcp::seq{seq};
  s.acknowledgment = tcp::seq{ack};
  s.flags = flags;
  s.window = window;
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
  CHECK_EQ(r->peer_endpoint().port(), 40001u);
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
  n.syn_cookies = false; // eviction alone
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
task<void> write_n(net::tcp_stream& s, buffer_pool& pool, std::uint32_t n) {
  vtr::lease l = pool.try_acquire();
  std::memset(l.append(n).data(), 'r', n);
  (void)co_await io::write_all(s, std::move(l));
}
} // namespace

TEST_CASE("netstack-ipv4: a closed connection held by a zero window does not stop SYN eviction") {
  // Before: any FIN-WAIT-1 connection made a SYN wait for it to drain, but one whose peer
  // closed its window and went silent never drains (it probes for minutes), so a SYN flood
  // then refused every new client.
  sim_network n(26);
  n.syn_cookies = false; // eviction alone
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  REQUIRE(l.has_value());
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  const std::uint32_t next = handshake(n, peer, h, 43000);
  REQUIRE(next != 0);
  io::result<net::tcp_stream> r = std::unexpected(io::error::io_failure);
  REQUIRE(n.run(accept_one(*l, &r), seconds(1)));
  REQUIRE(r.has_value());
  // The peer takes 100 bytes, then closes its window; 100 more wait for it to open.
  fixed_buffer_pool<2048, 4> pool;
  n.ex.spawn(write_n(*r, pool, 100));
  advance(n, milliseconds(1));
  peer.send(tcp_frame(h.port.mac(), addr(2), 43000, 1001, next + 100, tcp::flag::ack, 0));
  advance(n, milliseconds(1));
  n.ex.spawn(write_n(*r, pool, 100));
  advance(n, milliseconds(1));
  r->close(); // orphaned in FIN-WAIT-1 with data held
  advance(n, milliseconds(1));
  // A flood: the 32nd SYN on finds no free slot and evicts the oldest half-open one.
  for (std::uint16_t i = 0; i < 40; ++i) {
    peer.send(syn_frame(h.port.mac(), addr(2), static_cast<std::uint16_t>(44000 + i), 1000));
    advance(n, milliseconds(1));
  }
  CHECK_EQ(h.net.stats().tcp_syn_dropped, 0u);
  CHECK(h.net.stats().tcp_syn_evicted >= 8u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

namespace {
struct manual_clock {
  instant t{1'000'000'000};
  instant now() const noexcept { return t; }
};
} // namespace

namespace {
// A frame of segment `s` from the peer to the host at 10.0.0.2 (port fields included).
std::vector<std::byte> segment_frame(io::mac_address to_mac, const tcp::segment& s,
                                     std::span<const std::byte> payload = {}) {
  std::vector<std::byte> seg(tcp::header_length(s) + payload.size());
  if (!payload.empty())
    std::memcpy(seg.data() + tcp::header_length(s), payload.data(), payload.size());
  tcp::segment t = s;
  t.payload = std::span<const std::byte>(seg).subspan(tcp::header_length(s));
  tcp::write(seg, t, addr(99), addr(2));
  return ipv4_frame(to_mac, addr(2), ip::proto::tcp, seg, s.source_port);
}
// The TCP segments the host sent to peer port `dport`, parsed.
std::vector<tcp::segment> segments_to(const raw_peer& p, std::uint16_t dport) {
  std::vector<tcp::segment> v;
  for (auto& f : p.captured) {
    if (f.size() < 54 || load_be16(f.data() + 12) != ethernet::type_ipv4 ||
        std::to_integer<std::uint8_t>(f[23]) != ip::proto::tcp)
      continue;
    const std::size_t total = load_be16(f.data() + 16);
    auto s =
        tcp::parse(std::span<const std::byte>(f).subspan(34, total - 20), addr(2), addr(99), true);
    if (s && s->destination_port == dport)
      v.push_back(*s);
  }
  return v;
}
// Fills every free connection slot (32) with half-open connections, then sends `extra`
// more SYNs.
void syn_flood(sim_network& n, raw_peer& peer, net::testing::sim_host& h, int extra) {
  for (int i = 0; i < 32 + extra; ++i) {
    peer.send(syn_frame(h.port.mac(), addr(2), static_cast<std::uint16_t>(30000 + i),
                        1000u * static_cast<std::uint32_t>(i)));
    advance(n, milliseconds(1));
  }
}
task<void> read_into(net::tcp_stream& s, buffer_pool& pool, std::vector<std::byte>* out) {
  auto r = co_await s.read(pool.try_acquire());
  if (r.status) {
    auto b = r.buffer.bytes();
    out->assign(b.begin(), b.end());
  }
}
tcp::segment client_syn(std::uint16_t sport, bool options) {
  tcp::segment s;
  s.source_port = sport;
  s.destination_port = 80;
  s.sequence = tcp::seq{7000};
  s.flags = tcp::flag::syn;
  s.window = 65535;
  s.mss = 1400;
  if (options) {
    s.wscale = 7;
#if VTR_TCP_TIMESTAMPS
    s.has_ts = true;
    s.tsval = 555;
#endif
#if VTR_TCP_SACK
    s.sack_permitted = true;
#endif
  }
  return s;
}
} // namespace

TEST_CASE("netstack-ipv4: with SYN cookies a flood evicts nothing, and a client completing a "
          "cookie handshake gets a connection with its options (RFC 4987 3.6)") {
  for (const bool options : {true, false}) {
    sim_network n(27);
    auto& h = n.add_host(2);
    auto l = h.net.tcp_listen(80);
    REQUIRE(l.has_value());
    raw_peer peer(n.seg);
    n.ex.spawn(capture(peer));
    peer.send(arp_reply_to(h.port.mac(), addr(2)));
    advance(n, milliseconds(1));
    syn_flood(n, peer, h, 8);
    CHECK_EQ(h.net.connections_in_use(), 32u);
    CHECK_EQ(h.net.stats().tcp_syn_evicted, 0u);
    CHECK_EQ(h.net.stats().tcp_syn_cookies_sent, 8u);
    CHECK_EQ(h.net.stats().tcp_syn_dropped, 0u);
    // A client's SYN: answered with a cookie.
    peer.captured.clear();
    const tcp::segment syn = client_syn(41000, options);
    peer.send(segment_frame(h.port.mac(), syn));
    advance(n, milliseconds(1));
    CHECK_EQ(h.net.stats().tcp_syn_cookies_sent, 9u);
    auto out = segments_to(peer, 41000);
    REQUIRE(out.size() == 1u);
    const tcp::segment sa = out[0];
    REQUIRE(sa.has(tcp::flag::syn) && sa.has(tcp::flag::ack));
    CHECK(sa.acknowledgment == tcp::seq{7001});
    CHECK_EQ(sa.mss, 1460);
    {
      // The cookie's MAC is keyed by its own subkey of the secret, not the ISN key, which
      // also gives timestamp offsets (P9R-17).
      namespace in = net::internal;
      const auto secret = sim_network::host_type::config(h.port.mac(), {}, 2).secret;
      const std::uint32_t period = sa.sequence.v >> in::cookie_period_shift;
      const auto idx = static_cast<std::uint8_t>((sa.sequence.v >> in::cookie_mss_shift) & 7);
      const std::uint64_t w[3] = {std::uint64_t{addr(2).value} << 32 | addr(99).value,
                                  std::uint64_t{80} << 16 | 41000,
                                  in::cookie_word(period, idx, 7000)};
      CHECK_EQ(sa.sequence.v, in::cookie_value(period, idx,
                                               random::siphash24_words(
                                                   random::derive(secret, in::purpose_cookie), w)));
      CHECK(sa.sequence.v !=
            in::cookie_value(period, idx,
                             random::siphash24_words(random::derive(secret, in::purpose_isn), w)));
    }
#if VTR_TCP_TIMESTAMPS
    CHECK_EQ(sa.wscale, options ? 0 : -1); // 8 KiB buffers: shift 0, offered as asked
    CHECK_EQ(sa.has_ts, options);
    if (options)
      CHECK_EQ(sa.tsecr, 555u);
#endif
#if VTR_TCP_SACK
    CHECK_EQ(sa.sack_permitted, options);
#endif
    // Its ACK, with data: a connection, which the listener accepts.
    tcp::segment ack;
    ack.source_port = 41000;
    ack.destination_port = 80;
    ack.sequence = tcp::seq{7001};
    ack.acknowledgment = sa.sequence + 1;
    ack.flags = tcp::flag::ack | tcp::flag::psh;
    ack.window = 512; // scaled by 7 when negotiated
#if VTR_TCP_TIMESTAMPS
    if (options) {
      ack.has_ts = true;
      ack.tsval = 556;
      ack.tsecr = sa.tsval;
    }
#endif
    const std::byte hello[5] = {std::byte{'h'}, std::byte{'e'}, std::byte{'l'}, std::byte{'l'},
                                std::byte{'o'}};
    peer.captured.clear();
    peer.send(segment_frame(h.port.mac(), ack, hello));
    advance(n, milliseconds(1));
    CHECK_EQ(h.net.stats().tcp_syn_cookies_accepted, 1u);
    CHECK_EQ(h.net.stats().tcp_syn_evicted, 1u); // its slot: the oldest half-open one
    CHECK_EQ(h.net.stats().tcp_resets_sent, 0u);
    io::result<net::tcp_stream> r = std::unexpected(io::error::io_failure);
    REQUIRE(n.run(accept_one(*l, &r), seconds(1)));
    REQUIRE(r.has_value());
    fixed_buffer_pool<2048, 4> pool;
    std::vector<std::byte> got;
    REQUIRE(n.run(read_into(*r, pool, &got), seconds(1)));
    CHECK(got == std::vector<std::byte>(hello, hello + 5));
    // The connection's ACK of the data, with the negotiated options.
    advance(n, milliseconds(300));
    out = segments_to(peer, 41000);
    REQUIRE(!out.empty());
    CHECK(out.back().acknowledgment == tcp::seq{7006});
#if VTR_TCP_TIMESTAMPS
    CHECK_EQ(out.back().has_ts, options);
    if (options)
      CHECK_EQ(out.back().tsecr, 556u);
#endif
    peer.stop.request_cancel();
    advance(n, milliseconds(1));
  }
}

namespace {
task<void> write_some(net::tcp_stream& s, buffer_pool& pool, std::uint32_t n) {
  vtr::lease l = pool.try_acquire();
  std::memset(l.append(n).data(), 'c', n);
  (void)co_await io::write_all(s, std::move(l));
}
// A cookie for a SYN from `sport` (the host must be flooded), or nothing.
std::optional<tcp::seq> get_cookie(sim_network& n, raw_peer& peer, net::testing::sim_host& h,
                                   std::uint16_t sport) {
  peer.captured.clear();
  peer.send(segment_frame(h.port.mac(), client_syn(sport, false)));
  advance(n, milliseconds(1));
  auto out = segments_to(peer, sport);
  if (out.size() != 1)
    return std::nullopt;
  return out[0].sequence;
}
// Returns it: the handshake's ACK.
void return_cookie(sim_network& n, raw_peer& peer, net::testing::sim_host& h, std::uint16_t sport,
                   tcp::seq cookie) {
  tcp::segment a;
  a.source_port = sport;
  a.destination_port = 80;
  a.sequence = tcp::seq{7001};
  a.acknowledgment = cookie + 1;
  a.flags = tcp::flag::ack;
  a.window = 65535;
  peer.send(segment_frame(h.port.mac(), a));
  advance(n, milliseconds(1));
}
} // namespace

TEST_CASE("netstack-ipv4: a connection from a SYN cookie starts from the path MTU estimate and "
          "waits for room in the accept backlog") {
  sim_network n(29);
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  REQUIRE(l.has_value());
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  // The path to the peer learned at 576 (from an error about a UDP datagram).
  auto u = h.net.udp_bind(5353);
  REQUIRE(u.has_value());
  lower_path_to_peer(n, peer, h);
  REQUIRE(h.net.path_mtu(addr(99)) == 576);
  syn_flood(n, peer, h, 0);
  // Eight cookie connections fill the accept backlog; a ninth waits for room.
  tcp::seq cookies[9];
  for (std::uint16_t i = 0; i < 9; ++i) {
    auto c = get_cookie(n, peer, h, static_cast<std::uint16_t>(42000 + i));
    REQUIRE(c.has_value());
    cookies[i] = *c;
  }
  for (std::uint16_t i = 0; i < 9; ++i)
    return_cookie(n, peer, h, static_cast<std::uint16_t>(42000 + i), cookies[i]);
  CHECK_EQ(h.net.stats().tcp_syn_cookies_accepted, 8u);
  CHECK_EQ(h.net.stats().tcp_resets_sent, 0u); // the ninth is dropped, not reset
  io::result<net::tcp_stream> r = std::unexpected(io::error::io_failure);
  REQUIRE(n.run(accept_one(*l, &r), seconds(1)));
  REQUIRE(r.has_value());
  // Its data goes in segments that fit the path (576 - 40).
  fixed_buffer_pool<2048, 4> pool;
  peer.captured.clear();
  n.ex.spawn(write_some(*r, pool, 1400));
  advance(n, milliseconds(5));
  std::size_t largest = 0, total = 0;
  for (auto& s : segments_to(peer, 42000)) {
    largest = std::max(largest, s.payload.size());
    total += s.payload.size();
  }
  CHECK(total >= 536u); // the first window (the peer acknowledges nothing)
  CHECK_EQ(largest, 536u);
  // With room in the backlog, the ninth's retransmitted ACK is taken.
  return_cookie(n, peer, h, 42008, cookies[8]);
  CHECK_EQ(h.net.stats().tcp_syn_cookies_accepted, 9u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: a forged, altered or stale SYN cookie is reset, not accepted") {
  sim_network n(28);
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  REQUIRE(l.has_value());
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  syn_flood(n, peer, h, 0);
  peer.captured.clear();
  peer.send(segment_frame(h.port.mac(), client_syn(41001, false)));
  advance(n, milliseconds(1));
  auto out = segments_to(peer, 41001);
  REQUIRE(out.size() == 1u);
  const tcp::seq cookie = out[0].sequence;
  auto ack_with = [&](tcp::seq seq, tcp::seq ack) {
    tcp::segment a;
    a.source_port = 41001;
    a.destination_port = 80;
    a.sequence = seq;
    a.acknowledgment = ack;
    a.flags = tcp::flag::ack;
    a.window = 8192;
    peer.send(segment_frame(h.port.mac(), a));
    advance(n, milliseconds(1));
  };
  const auto resets = h.net.stats().tcp_resets_sent;
  ack_with(tcp::seq{7001}, cookie + 2);                // not the cookie
  ack_with(tcp::seq{7001}, cookie + (1 + (1u << 16))); // a MAC bit far from the low ones
  ack_with(tcp::seq{7001}, cookie + (1 + (1u << 24))); // another MSS index
  ack_with(tcp::seq{7002}, cookie + 1);                // another client ISN
  CHECK_EQ(h.net.stats().tcp_resets_sent, resets + 4);
  CHECK_EQ(h.net.stats().tcp_syn_cookies_accepted, 0u);
  // Two periods later (at least 128 s): stale.
  advance(n, seconds(130));
  peer.send(arp_reply_to(h.port.mac(), addr(2))); // the neighbor entry has expired
  advance(n, milliseconds(1));
  ack_with(tcp::seq{7001}, cookie + 1);
  CHECK_EQ(h.net.stats().tcp_resets_sent, resets + 5);
  CHECK_EQ(h.net.stats().tcp_syn_cookies_accepted, 0u);
  // A fresh one returned within a period (63 s later: perhaps in the next) is good.
  syn_flood(n, peer, h, 0); // the first flood's handshakes have timed out
  peer.captured.clear();
  peer.send(segment_frame(h.port.mac(), client_syn(41001, false)));
  advance(n, milliseconds(1));
  out = segments_to(peer, 41001);
  REQUIRE(out.size() == 1u);
  CHECK_EQ(h.net.stats().tcp_syn_cookies_sent, 2u);
  advance(n, seconds(63));
  ack_with(tcp::seq{7001}, out[0].sequence + 1);
  CHECK_EQ(h.net.stats().tcp_syn_cookies_accepted, 1u);
  CHECK_EQ(h.net.stats().tcp_resets_sent, resets + 5);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: frames waiting on evicted ARP resolutions are released") {
  manual_clock clock;
  fixed_buffer_pool<2048, 64> tx, rx;
  std::vector<std::byte> mem(net::sized_stack<>::tcp_memory_needed());
  net::stack_config cfg{.secret = random::key{5, 6}};
  cfg.mac = io::mac_address{{0x02, 0, 0, 0, 0, 0x02}};
  cfg.ip = {addr(2), 24, {}};
  net::sized_stack<> st(cfg, time::clock_ref(clock), tx, mem);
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

// --- configuration: TTL, Diffserv, table sizes, window scaling ---------------------------

namespace {
// A stack driven directly (no simulated link), configured with TTL 17 and DSCP AF11.
struct direct_stack {
  fixed_clock clock;
  fixed_buffer_pool<2048, 8> tx, rx;
  std::vector<std::byte> mem = std::vector<std::byte>(net::sized_stack<>::tcp_memory_needed());
  net::stack_config cfg = make_config();
  net::sized_stack<> st{cfg, time::clock_ref(clock), tx, mem};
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
    std::vector<std::byte> mem(net::sized_stack<>::tcp_memory_needed());
    net::stack_config c = direct_stack::make_config();
    c.ttl = 0;
    net::sized_stack<> st{c, time::clock_ref(clock), tx, mem};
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
    REQUIRE(a.await_ready()); // refused at once
    auto r = a.await_resume();
    REQUIRE(!r.has_value());
    CHECK(r.error() == io::error::invalid_argument);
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
  constexpr net::stack_limits limits{.connections = 200,
                                     .listeners = 1,
                                     .udp_sockets = 0,
                                     .arp_pending = 2,
                                     .reassembly = 0,
                                     .path_mtus = 0};
  using big_stack = net::sized_stack<limits>;
  fixed_clock clock;
  fixed_buffer_pool<2048, 16> tx, rx;
  net::stack_config cfg{.secret = random::key{5, 6}};
  cfg.mac = io::mac_address{{0x02, 0, 0, 0, 0, 0x02}};
  cfg.ip = {addr(2), 24, {}};
  cfg.tcp_rx_buffer = cfg.tcp_tx_buffer = 1024;
  std::vector<std::byte> mem(big_stack::tcp_memory_needed(cfg));
  CHECK_EQ(mem.size(), 200u * 2048);
  big_stack st(cfg, time::clock_ref(clock), tx, mem);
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
  REQUIRE(l.has_value());
  auto l2 = st.tcp_listen(81); // one listener
  CHECK(!l2 && l2.error() == io::error::no_buffer_space);
  auto u = st.udp_bind(53); // no UDP sockets
  CHECK(!u && u.error() == io::error::no_buffer_space);

  for (std::uint16_t i = 0; i < 200; ++i)
    feed(syn_frame(cfg.mac, addr(2), static_cast<std::uint16_t>(4000 + i), 1000u * i));
  CHECK_EQ(st.connections_in_use(), 200u);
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
task<void> send_one(net::udp_socket& s, io::ipv4_endpoint to) {
  fixed_buffer_pool<2048, 1> pool;
  auto b = pool.try_acquire();
  b.append(10);
  (void)co_await s.send_to(std::move(b), to);
}
task<void> ttl_scenario(sim_network& n, sim::packet_port& sniffer, std::vector<seen_datagram>* seen,
                        bool* ok) {
  io::cancel_source stop;
  n.ex.spawn(record_ttls(sniffer, seen, stop.token()));
  auto& a = n.hosts[0]->net; // 10.0.0.1
  auto& b = n.hosts[1]->net; // 10.0.0.2
  {
    auto u = a.udp_bind(0);
    co_await send_one(*u, {addr(2), 1001}); // default: 64
    u->set_ttl(7);
    co_await send_one(*u, {addr(2), 1002});                                     // 7
    co_await send_one(*u, {io::ipv4_address::from_octets(224, 0, 0, 9), 1003}); // 7 as well
    u->set_ttl(0);
    co_await send_one(*u, {io::ipv4_address::from_octets(224, 0, 0, 9), 1004}); // 1 again
  }
  {
    auto u = a.udp_bind(0); // the slot's setting does not outlive its socket
    co_await send_one(*u, {addr(2), 1005});
  }
  auto l = b.tcp_listen(80);
  net::tcp_stream client, server;
  co_await when_all(accept_into(*l, &server), connect_into(a, {addr(2), 80}, &client));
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
  co_await when_all(accept_into(*l_near, &s1), connect_into(n.hosts[0]->net, {addr(3), 80}, &c1));
  co_await when_all(accept_into(*l_far, &s2), connect_into(n.hosts[0]->net, {far(2), 80}, &c2));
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
  REQUIRE(s.has_value());
  n.ex.spawn(send_to_closed(*s, pool, {addr(99), 9}));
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
    auto b = h.net.udp_bind(4000);
    REQUIRE(b.has_value());
    s.emplace(std::move(*b));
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
  REQUIRE(sock.has_value());
  std::vector<std::byte> got;
  n.ex.spawn(receive_one(*sock, rx, &got));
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
  REQUIRE(sock.has_value());
  std::vector<std::byte> got;
  n.ex.spawn(receive_one(*sock, rx, &got));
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
  REQUIRE(s.has_value());
  for (int i = 0; i < 8; ++i)
    n.ex.spawn(send_to_closed(*s, pool, {addr(99), 9}));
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
  REQUIRE(l.has_value());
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
  REQUIRE(l80.has_value());
  REQUIRE(l81.has_value());
  net::tcp_stream s80, s81, c;
  n.ex.spawn(accept_into(*l80, &s80));
  n.ex.spawn(accept_into(*l81, &s81));
  n.ex.spawn(connect_into(a.net, {addr(2), 81}, &c));
  REQUIRE(n.run_until([&] { return s81.valid() && c.valid(); }, seconds(2)));
  advance(n, milliseconds(100));
  CHECK(!s80.valid()); // the other listener still waits
  l80->close();
}

TEST_CASE("netstack-ipv4: a SYN from a broadcast source address is dropped (RFC 9293 3.9.1)") {
  sim_network n(28);
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  REQUIRE(l.has_value());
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

// --- ARP and address conflicts (RFC 5227) ------------------------------------------------

namespace {
// An ARP packet from the raw peer, broadcast.
std::vector<std::byte> peer_arp(ethernet::arp_op op, io::ipv4_address sender_ip,
                                io::ipv4_address target_ip) {
  std::vector<std::byte> arp(60);
  ethernet::write(arp, {io::mac_address::broadcast(), peer_mac, ethernet::type_arp});
  ethernet::write_arp(std::span(arp).subspan(14), {op, peer_mac, sender_ip, {}, target_ip});
  return arp;
}
const io::ipv4_address probed = io::ipv4_address::from_octets(10, 0, 0, 50);
} // namespace

TEST_CASE(
    "netstack-ipv4: another host's probe for the address we probe is a conflict (RFC 5227 2.1.1)") {
  sim_network n(32);
  auto& h = n.add_host(2, false);
  raw_peer peer(n.seg);
  h.net.probe_address(probed);
  advance(n, milliseconds(1));
  peer.send(peer_arp(ethernet::arp_op::request, {}, addr(51))); // a probe for another address
  advance(n, milliseconds(1));
  CHECK(!h.net.probe_conflict());
  peer.send(peer_arp(ethernet::arp_op::request, {}, probed)); // sender IP zero: a probe
  advance(n, milliseconds(1));
  CHECK(h.net.probe_conflict());
}

TEST_CASE("netstack-ipv4: any ARP packet from the probed address is a conflict (RFC 5227 2.1.1)") {
  for (auto op : {ethernet::arp_op::reply, ethernet::arp_op::request}) {
    sim_network n(33);
    auto& h = n.add_host(2, false);
    raw_peer peer(n.seg);
    h.net.probe_address(probed);
    advance(n, milliseconds(1));
    peer.send(peer_arp(op, probed, addr(99)));
    advance(n, milliseconds(1));
    CHECK(h.net.probe_conflict());
  }
}

TEST_CASE("netstack-ipv4: a defence is one broadcast ARP announcement (RFC 5227 2.4)") {
  sim_network n(34);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  advance(n, seconds(5)); // the configuration's own announcements are done
  n.ex.spawn(capture(peer));
  peer.send(peer_arp(ethernet::arp_op::request, addr(2), addr(2))); // another host claims .2
  advance(n, milliseconds(100));
  REQUIRE(h.net.stats().address_defended == 1u);
  unsigned announcements = 0;
  for (const auto& f : peer.captured) {
    if (load_be16(f.data() + 12) != ethernet::type_arp)
      continue;
    auto a = ethernet::parse_arp(std::span(f).subspan(14));
    REQUIRE(a.has_value());
    CHECK(std::memcmp(f.data(), io::mac_address::broadcast().bytes.data(), 6) == 0);
    CHECK(a->sender_ip == addr(2));
    CHECK(a->target_ip == addr(2));
    ++announcements;
  }
  CHECK_EQ(announcements, 1u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: ARP replies are unicast to the requester (RFC 5227 2.6)") {
  sim_network n(35);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  advance(n, seconds(5));
  n.ex.spawn(capture(peer));
  peer.send(peer_arp(ethernet::arp_op::request, addr(99), addr(2)));
  advance(n, milliseconds(10));
  REQUIRE(peer.count(ethernet::type_arp) == 1u);
  const auto& f = peer.captured.back();
  CHECK(std::memcmp(f.data(), peer_mac.bytes.data(), 6) == 0);
  // RFC 826: sender and target swapped, our hardware address filled in, op reply.
  auto a = ethernet::parse_arp(std::span(f).subspan(14));
  REQUIRE(a.has_value());
  CHECK(a->op == ethernet::arp_op::reply);
  CHECK(a->sender_mac == h.port.mac());
  CHECK(a->sender_ip == addr(2));
  CHECK(a->target_mac == peer_mac);
  CHECK(a->target_ip == addr(99));
  // A request for another address is not answered.
  peer.send(peer_arp(ethernet::arp_op::request, addr(99), addr(3)));
  advance(n, milliseconds(10));
  CHECK_EQ(peer.count(ethernet::type_arp), 1u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: giving up the address resets its TCP connections (RFC 5227 2.4)") {
  sim_network n(36);
  auto& h = n.add_host(2);
  auto l = h.net.tcp_listen(80);
  REQUIRE(l.has_value());
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, seconds(5));
  REQUIRE(handshake(n, peer, h, 40000) != 0);
  peer.captured.clear();
  peer.send(peer_arp(ethernet::arp_op::request, addr(2), addr(2))); // defended
  advance(n, milliseconds(10));
  peer.send(peer_arp(ethernet::arp_op::request, addr(2), addr(2))); // given up
  advance(n, milliseconds(10));
  REQUIRE(h.net.address_lost());
  bool rst = false;
  for (const auto& f : peer.captured)
    if (f.size() >= 54 && load_be16(f.data() + 12) == ethernet::type_ipv4 &&
        std::to_integer<std::uint8_t>(f[23]) == ip::proto::tcp)
      rst |= (std::to_integer<std::uint8_t>(f[14 + 20 + 13]) & tcp::flag::rst) != 0;
  CHECK(rst); // the peer is told, before the address goes
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

// --- IGMP (RFC 2236, RFC 1112) -----------------------------------------------------------

namespace {
// A host that joined 224.0.0.251 and finished its unsolicited reports; the peer captures.
struct igmp_lab {
  sim_network n{40};
  net::testing::sim_host& h = n.add_host(2);
  raw_peer peer{n.seg};
  const io::ipv4_address group = io::ipv4_address::from_octets(224, 0, 0, 251);
  const io::ipv4_address all = io::ipv4_address::from_octets(224, 0, 0, 1);
  igmp_lab() {
    n.ex.spawn(capture(peer));
    h.net.join_group(group);
    advance(n, seconds(11));
    peer.captured.clear();
  }
  ~igmp_lab() {
    peer.stop.request_cancel();
    advance(n, milliseconds(1));
  }
  std::size_t count(int type) const {
    return peer.count(ethernet::type_ipv4, ip::proto::igmp, type);
  }
  // An IGMP message of `len` octets to `to` (checksum over all of it unless `bad`).
  void send(std::uint8_t type, std::uint8_t max_resp, io::ipv4_address grp, io::ipv4_address to,
            std::size_t len = 8, bool bad = false) {
    std::vector<std::byte> m(len);
    m[0] = std::byte{type};
    m[1] = std::byte{max_resp};
    store_be32(m.data() + 4, grp.value);
    store_be16(m.data() + 2, static_cast<std::uint16_t>(ip::checksum(m) ^ (bad ? 1 : 0)));
    peer.send(ipv4_frame(io::mac_address::for_ipv4_multicast(to), to, ip::proto::igmp, m));
  }
  void query(std::uint8_t max_resp) { send(ip::igmp::membership_query, max_resp, {}, all); }
};
} // namespace

TEST_CASE("netstack-ipv4: an IGMP message with a bad checksum is ignored (RFC 2236 2.3)") {
  igmp_lab l;
  l.send(ip::igmp::membership_query, 10, {}, l.all, 8, true);
  advance(l.n, seconds(2));
  CHECK_EQ(l.count(ip::igmp::v2_report), 0u);
  l.query(10); // the same query, intact, is answered
  advance(l.n, seconds(2));
  CHECK_EQ(l.count(ip::igmp::v2_report), 1u);
}

TEST_CASE("netstack-ipv4: octets past an IGMP message's first eight are ignored (RFC 2236 2.5)") {
  igmp_lab l;
  l.send(ip::igmp::membership_query, 10, {}, l.all, 12); // a longer (IGMPv3-sized) query
  advance(l.n, seconds(2));
  CHECK_EQ(l.count(ip::igmp::v2_report), 1u);
}

TEST_CASE("netstack-ipv4: the all-systems group is never reported (RFC 2236 6)") {
  igmp_lab l;
  l.h.net.join_group(l.all);
  l.query(10);
  advance(l.n, seconds(12));
  for (const auto& f : l.peer.captured)
    if (f.size() >= 42 && std::to_integer<std::uint8_t>(f[23]) == ip::proto::igmp)
      CHECK(load_be32(f.data() + 14 + 24 + 4) != l.all.value); // the reported group
  CHECK_EQ(l.count(ip::igmp::v2_report), 1u);                  // 224.0.0.251 only
}

TEST_CASE("netstack-ipv4: a query with Max Response Time 0 is IGMPv1: answer within 10 s with v1 "
          "reports (RFC 2236 4)") {
  igmp_lab l;
  l.query(0);
  advance(l.n, seconds(10) + milliseconds(10));
  CHECK_EQ(l.count(ip::igmp::v1_report), 1u); // an IGMPv1 querier is present: v1 (row 15)
  CHECK_EQ(l.count(ip::igmp::v2_report), 0u);
}

TEST_CASE(
    "netstack-ipv4: IGMPv1 querier state lasts 400 s, then v2 again, joins included (RFC 2236 4)") {
  igmp_lab l;
  l.query(0);
  advance(l.n, seconds(11));
  const auto other = io::ipv4_address::from_octets(224, 0, 0, 252);
  l.h.net.join_group(other); // unsolicited: v1 while the v1 querier is present
  advance(l.n, seconds(11));
  CHECK_EQ(l.count(ip::igmp::v1_report), 3u); // the solicited one, the join and its repeat
  l.h.net.leave_group(other);                 // no Leave to an IGMPv1 querier (row 17)
  advance(l.n, milliseconds(10));
  CHECK_EQ(l.count(ip::igmp::leave), 0u);
  l.query(10); // a v2 query does not end the v1 state: the state is a timer, not the last type
  advance(l.n, seconds(2));
  CHECK_EQ(l.count(ip::igmp::v1_report), 4u);
  advance(l.n, seconds(400)); // Version 1 Router Present Timeout
  l.query(10);
  advance(l.n, seconds(2));
  CHECK_EQ(l.count(ip::igmp::v2_report), 1u);
}

TEST_CASE("netstack-ipv4: a v1 report from another member suppresses ours (RFC 2236 3)") {
  igmp_lab l;
  l.query(100); // up to 10 s: the other member answers first
  advance(l.n, microseconds(10));
  l.send(ip::igmp::v1_report, 0, l.group, l.group);
  advance(l.n, seconds(11));
  CHECK_EQ(l.count(ip::igmp::v2_report), 0u);
  CHECK_EQ(l.count(ip::igmp::v1_report), 0u);
}

TEST_CASE("netstack-ipv4: a query with a shorter Max Response Time replaces a pending delay (RFC "
          "2236 3)") {
  igmp_lab l;
  l.query(100); // a delay of up to 10 s is pending
  advance(l.n, microseconds(10));
  REQUIRE(l.count(ip::igmp::v2_report) == 0u);
  l.query(5); // up to 0.5 s now
  advance(l.n, milliseconds(510));
  CHECK_EQ(l.count(ip::igmp::v2_report), 1u);
  advance(l.n, seconds(11));
  CHECK_EQ(l.count(ip::igmp::v2_report), 1u); // replaced, not sent twice
}

TEST_CASE("netstack-ipv4: multicast for groups not joined is dropped (RFC 1112 7.2)") {
  sim_network n(41);
  auto& h = n.add_host(2);
  const auto joined = io::ipv4_address::from_octets(224, 0, 0, 251);
  const auto other = io::ipv4_address::from_octets(239, 1, 1, 1);
  h.net.join_group(joined);
  fixed_buffer_pool<2048, 4> rx;
  auto sock = h.net.udp_bind(5000);
  REQUIRE(sock.has_value());
  std::vector<std::byte> got;
  n.ex.spawn(receive_one(*sock, rx, &got));
  raw_peer peer(n.seg);
  peer.send(ipv4_frame(io::mac_address::for_ipv4_multicast(other), other, ip::proto::udp,
                       udp_datagram(other, 5000, 7, 5)));
  advance(n, milliseconds(10));
  CHECK(got.empty());
  peer.send(ipv4_frame(io::mac_address::for_ipv4_multicast(joined), joined, ip::proto::udp,
                       udp_datagram(joined, 5000, 9, 6)));
  REQUIRE(n.run_until([&] { return !got.empty(); }, seconds(1)));
  CHECK_EQ(got.size(), 9u); // the joined group's datagram, not the other's
}

TEST_CASE("netstack-ipv4: a new address reports the joined groups again (RFC 2236 3)") {
  igmp_lab l;
  l.h.net.configure({io::ipv4_address::from_octets(10, 0, 0, 7), 24, {}});
  advance(l.n, seconds(11));
  CHECK(l.count(ip::igmp::v2_report) >= 1u);
  bool from_new = false;
  for (const auto& f : l.peer.captured)
    if (f.size() >= 42 && std::to_integer<std::uint8_t>(f[23]) == ip::proto::igmp)
      from_new |= load_be32(f.data() + 26) == io::ipv4_address::from_octets(10, 0, 0, 7).value;
  CHECK(from_new);
}

// --- ICMP replies, broadcast forms and redirects (RFC 1122) ------------------------------

namespace {
// `f` with another IP source (and no UDP checksum, which covered the old one).
std::vector<std::byte> resourced(std::vector<std::byte> f, io::ipv4_address src) {
  store_be32(f.data() + 14 + 12, src.value);
  store_be16(f.data() + 14 + 10, 0);
  store_be16(f.data() + 14 + 10, ip::checksum(std::span(f).subspan(14, 20)));
  if (std::to_integer<std::uint8_t>(f[23]) == ip::proto::udp)
    store_be16(f.data() + 14 + 20 + 6, 0);
  return f;
}
std::vector<std::byte> icmp_message(io::mac_address mac, io::ipv4_address to, std::uint8_t type) {
  std::byte m[16]{};
  m[0] = std::byte{type};
  store_be16(m + 4, 7);
  store_be16(m + 2, ip::checksum(m));
  return ipv4_frame(mac, to, ip::proto::icmp, m);
}
const std::vector<std::byte>* first_icmp(const raw_peer& p, std::uint8_t type) {
  for (const auto& f : p.captured)
    if (f.size() >= 42 && load_be16(f.data() + 12) == ethernet::type_ipv4 &&
        std::to_integer<std::uint8_t>(f[23]) == ip::proto::icmp &&
        std::to_integer<std::uint8_t>(f[34]) == type)
      return &f;
  return nullptr;
}
} // namespace

TEST_CASE("netstack-ipv4: ICMP errors and echo replies follow RFC 1122 3.2.2") {
  sim_network n(42);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  const auto bcast_mac = io::mac_address::broadcast();
  const auto subnet = io::ipv4_address::from_octets(10, 0, 0, 255);
  const auto limited = io::ipv4_address::from_octets(255, 255, 255, 255);
  const auto all_hosts = io::ipv4_address::from_octets(224, 0, 0, 1);
  const auto all_mac = io::mac_address::for_ipv4_multicast(all_hosts);
  const auto d = udp_datagram(addr(2), 9, 100, 1); // port 9 is closed
  // 3.2.2: no error about a datagram to a broadcast or multicast address, one sent as a
  // link-layer broadcast, a non-initial fragment, or one from a broadcast or multicast
  // source (3.2.1.3: those are discarded); none for another host's datagram either.
  peer.send(ipv4_frame(bcast_mac, subnet, ip::proto::udp, udp_datagram(subnet, 9, 100, 1), 2));
  peer.send(ipv4_frame(bcast_mac, limited, ip::proto::udp, udp_datagram(limited, 9, 100, 1), 3));
  peer.send(ipv4_frame(all_mac, all_hosts, ip::proto::udp, udp_datagram(all_hosts, 9, 100, 1), 4));
  peer.send(ipv4_frame(bcast_mac, addr(2), ip::proto::udp, d, 5));
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, d, 6, 1, false));
  peer.send(resourced(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, d, 7), limited));
  peer.send(resourced(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, d, 8), subnet));
  peer.send(resourced(ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, d, 9),
                      io::ipv4_address::from_octets(224, 0, 0, 9)));
  peer.send(
      ipv4_frame(h.port.mac(), addr(7), ip::proto::udp, udp_datagram(addr(7), 9, 100, 1), 10));
  // 3.2.2: an unknown ICMP type is discarded; 3.2.2.6: echo requests to a broadcast or
  // multicast address are discarded.
  peer.send(icmp_message(h.port.mac(), addr(2), 42));
  peer.send(icmp_message(bcast_mac, subnet, ip::icmp::echo_request));
  peer.send(icmp_message(all_mac, all_hosts, ip::icmp::echo_request));
  advance(n, milliseconds(20));
  CHECK_EQ(peer.count(ethernet::type_ipv4, ip::proto::icmp), 0u);
  CHECK_EQ(h.net.stats().icmp_errors_sent, 0u);

  // One datagram that does earn an error: it comes from our address with TOS 0 and quotes
  // the datagram as received, beyond its first 8 octets (3.2.2).
  auto sent = ipv4_frame(h.port.mac(), addr(2), ip::proto::udp, d, 11);
  sent[15] = std::byte{0x10}; // TOS
  store_be16(sent.data() + 14 + 10, 0);
  store_be16(sent.data() + 14 + 10, ip::checksum(std::span(sent).subspan(14, 20)));
  peer.send(sent);
  // 3.2.2.6: an echo reply comes from the address the request was sent to.
  peer.send(icmp_message(h.port.mac(), addr(2), ip::icmp::echo_request));
  advance(n, milliseconds(20));
  const auto* e = first_icmp(peer, ip::icmp::dest_unreachable);
  REQUIRE(e != nullptr);
  const auto& f = *e;
  CHECK_EQ(std::to_integer<int>(f[15]), 0);
  CHECK_EQ(load_be32(f.data() + 26), addr(2).value);
  const std::size_t quoted = sent.size() - 14; // 20 + 8 + 100 octets
  REQUIRE(f.size() >= 14 + 20 + 8 + quoted);
  CHECK_EQ(load_be16(f.data() + 16), 20 + 8 + quoted);
  CHECK(std::memcmp(f.data() + 14 + 20 + 8, sent.data() + 14, quoted) == 0);
  const auto* r = first_icmp(peer, ip::icmp::echo_reply);
  REQUIRE(r != nullptr);
  CHECK_EQ(load_be32(r->data() + 26), addr(2).value);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: an echo reply returns identifier, sequence and data; bad checksums get "
          "none (RFC 792)") {
  sim_network n(45);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  std::vector<std::byte> body(8 + 37); // odd length: the checksum pads
  body[0] = std::byte{ip::icmp::echo_request};
  store_be16(body.data() + 4, 0xbeef); // identifier
  store_be16(body.data() + 6, 0x0102); // sequence
  for (std::size_t i = 8; i < body.size(); ++i)
    body[i] = static_cast<std::byte>(i * 7);
  store_be16(body.data() + 2, ip::checksum(body));
  auto bad = body;
  bad[20] ^= std::byte{0x40}; // corrupted after the checksum was computed
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, bad));
  advance(n, milliseconds(10));
  CHECK(first_icmp(peer, ip::icmp::echo_reply) == nullptr);
  CHECK_EQ(h.net.stats().icmp_echo, 0u);
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, body));
  advance(n, milliseconds(10));
  const auto* r = first_icmp(peer, ip::icmp::echo_reply);
  REQUIRE(r != nullptr);
  const auto icmp = std::span(*r).subspan(34);
  REQUIRE(icmp.size() >= body.size());
  CHECK_EQ(load_be16(icmp.data() + 4), 0xbeef);
  CHECK_EQ(load_be16(icmp.data() + 6), 0x0102);
  CHECK(std::memcmp(icmp.data() + 8, body.data() + 8, body.size() - 8) == 0);
  CHECK_EQ(ip::checksum(icmp.first(body.size())), 0); // a valid checksum of its own
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

namespace {
// Records the destination address of every datagram the socket receives, until `stop`.
task<void> destinations(net::udp_socket& s, std::vector<io::ipv4_address>* out,
                        io::cancel_token stop) {
  fixed_buffer_pool<2048, 4> pool;
  for (;;) {
    auto c = co_await s.receive_from(pool.try_acquire(), stop);
    if (!c.status)
      co_return;
    out->push_back(c.status->destination);
  }
}
} // namespace

TEST_CASE("netstack-ipv4: UDP takes both broadcast forms and all-hosts, and reports the "
          "destination (RFC 1122 3.3.6, 4.1.3.5)") {
  sim_network n(44);
  auto& h = n.add_host(2);
  auto s = h.net.udp_bind(5000);
  REQUIRE(s.has_value());
  io::cancel_source stop;
  std::vector<io::ipv4_address> got;
  n.ex.spawn(destinations(*s, &got, stop.token()));
  raw_peer peer(n.seg);
  const auto bcast_mac = io::mac_address::broadcast();
  const auto limited = io::ipv4_address::from_octets(255, 255, 255, 255);
  const auto subnet = io::ipv4_address::from_octets(10, 0, 0, 255);
  const auto all_hosts = io::ipv4_address::from_octets(224, 0, 0, 1);
  const auto zero_form = io::ipv4_address::from_octets(10, 0, 0, 0); // obsolete 0 broadcast
  for (auto [mac, to] : {std::pair{bcast_mac, limited}, std::pair{bcast_mac, subnet},
                         std::pair{io::mac_address::for_ipv4_multicast(all_hosts), all_hosts},
                         std::pair{h.port.mac(), addr(2)},
                         std::pair{bcast_mac, addr(2)}, // unicast IP, link-layer broadcast
                         std::pair{bcast_mac, zero_form}}) {
    peer.send(ipv4_frame(mac, to, ip::proto::udp, udp_datagram(to, 5000, 10, 1)));
    advance(n, milliseconds(2));
  }
  stop.request_cancel();
  advance(n, milliseconds(1));
  // 3.3.6: the -1 forms and all-hosts are taken; a unicast datagram in a link-layer
  // broadcast is discarded; the 0 form is not accepted. 4.1.3.5: each carries the
  // address it was sent to. (Until 2026-12-08 the subnet broadcast was refused: its
  // link-layer broadcast was taken for a link-layer-only one.)
  REQUIRE(got.size() == 4u);
  CHECK(got[0] == limited);
  CHECK(got[1] == subnet);
  CHECK(got[2] == all_hosts);
  CHECK(got[3] == addr(2));
}

namespace {
// What a host at .2 (gateway .1) puts on the link for UDP to an off-link host, both
// broadcast forms and a group, after an optional Redirect from its gateway saying "send
// to 192.0.2.1 through 10.0.0.50".
struct sent_frames {
  bool via_gateway = false, via_redirect = false;
  unsigned broadcast = 0, multicast = 0;
};
sent_frames udp_after(bool redirected) {
  sim_network n(43);
  auto& h = n.add_host(2, ip::interface_config{addr(2), 24, addr(1)}); // gateway .1
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  const auto far = io::ipv4_address::from_octets(192, 0, 2, 1);
  std::vector<std::byte> quoted(28);
  quoted[0] = std::byte{0x45};
  quoted[8] = std::byte{64};
  quoted[9] = std::byte{ip::proto::udp};
  store_be32(quoted.data() + 12, addr(2).value);
  store_be32(quoted.data() + 16, far.value);
  std::vector<std::byte> redirect(8 + 28);
  redirect[0] = std::byte{ip::icmp::redirect};
  redirect[1] = std::byte{1}; // for the host
  store_be32(redirect.data() + 4, addr(50).value);
  std::memcpy(redirect.data() + 8, quoted.data(), 28);
  store_be16(redirect.data() + 2, ip::checksum(redirect));
  if (redirected)
    peer.send(resourced(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, redirect), addr(1)));
  advance(n, milliseconds(5));
  auto s = h.net.udp_bind(4000);
  VTR_ASSERT(s.has_value());
  n.ex.spawn(send_one(*s, {far, 9}));
  n.ex.spawn(send_one(*s, {io::ipv4_address::from_octets(255, 255, 255, 255), 9}));
  n.ex.spawn(send_one(*s, {io::ipv4_address::from_octets(10, 0, 0, 255), 9}));
  n.ex.spawn(send_one(*s, {io::ipv4_address::from_octets(224, 0, 0, 251), 9}));
  advance(n, milliseconds(20));
  sent_frames out;
  for (const auto& f : peer.captured) {
    const auto type = load_be16(f.data() + 12);
    if (type == ethernet::type_arp) {
      auto a = ethernet::parse_arp(std::span(f).subspan(14));
      VTR_ASSERT(a.has_value());
      out.via_gateway |= a->target_ip == addr(1);
      out.via_redirect |= a->target_ip == addr(50);
    } else if (type == ethernet::type_ipv4 && std::to_integer<int>(f[23]) == ip::proto::udp) {
      const io::ipv4_address dst{load_be32(f.data() + 30)};
      if (dst.is_multicast())
        out.multicast +=
            std::memcmp(f.data(), io::mac_address::for_ipv4_multicast(dst).bytes.data(), 6) == 0;
      else
        out.broadcast += std::memcmp(f.data(), io::mac_address::broadcast().bytes.data(), 6) == 0;
    }
  }
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
  return out;
}
} // namespace

TEST_CASE("netstack-ipv4: Redirects are ignored (RFC 1122 3.2.2.2)") {
  const sent_frames out = udp_after(true);
  CHECK(out.via_gateway);   // the off-link datagram still goes to the configured gateway
  CHECK(!out.via_redirect); // the Redirect changed nothing
}

TEST_CASE("netstack-ipv4: broadcast and multicast go to link-layer group addresses (RFC 1122 "
          "3.3.6)") {
  const sent_frames out = udp_after(false);
  CHECK_EQ(out.broadcast, 2u); // both broadcast forms as link-layer broadcasts
  CHECK_EQ(out.multicast, 1u); // multicast to the group's link-layer address
}

// --- echo requests (RFC 1122 3.2.2.6) ------------------------------------------------------

namespace {
struct pinged {
  bool done = false;
  io::completion<net::echo_reply> c{std::unexpected(io::error::closed), {}};
};
task<void> ping_into(net::stack& st, io::ipv4_address to, std::uint16_t id, std::uint16_t seq,
                     lease data, io::cancel_token t, pinged* out) {
  out->c = co_await st.ping(to, id, seq, std::move(data), t);
  out->done = true;
}
// The same with the awaiter kept past its wait: `waiting` is how many pings the stack
// still lists after the wait ends, while the awaiter lives.
task<void> ping_held(net::stack& st, io::ipv4_address to, std::uint16_t id, std::uint16_t seq,
                     lease data, io::cancel_token t, pinged* out, std::size_t* waiting) {
  auto a = st.ping(to, id, seq, std::move(data), t);
  out->c = co_await a;
  *waiting = st.pings_waiting();
  out->done = true;
}
lease filled(buffer_pool& pool, std::size_t n, std::uint8_t seed) {
  auto l = pool.try_acquire();
  auto d = l.append(static_cast<std::uint32_t>(n));
  for (std::size_t i = 0; i < n; ++i)
    d[i] = static_cast<std::byte>((i * 7 + seed) & 0xff);
  return l;
}
std::vector<std::byte> icmp_echo_reply(std::uint16_t id, std::uint16_t seq,
                                       std::span<const std::byte> data) {
  std::vector<std::byte> m(8);
  m[0] = std::byte{ip::icmp::echo_reply};
  store_be16(m.data() + 4, id);
  store_be16(m.data() + 6, seq);
  m.insert(m.end(), data.begin(), data.end());
  store_be16(m.data() + 2, ip::checksum(m));
  return m;
}
} // namespace

TEST_CASE("netstack-ipv4: a ping gets its reply: identifier, sequence, data and RTT; several "
          "wait at once; a large one goes in fragments") {
  fixed_buffer_pool<4096, 4> reasm_a, reasm_b; // outlive the stacks
  sim_network n(61);
  auto& a = n.add_host(1);
  auto& b = n.add_host(2);
  a.net.enable_reassembly(reasm_a);
  b.net.enable_reassembly(reasm_b);
  fixed_buffer_pool<4096, 6> pool;
  pinged p1, p2, big;
  n.ex.spawn(ping_into(a.net, addr(2), 0x4242, 1, filled(pool, 56, 1), {}, &p1));
  n.ex.spawn(ping_into(a.net, addr(2), 0x4242, 2, filled(pool, 10, 2), {}, &p2));
  n.ex.spawn(ping_into(a.net, addr(2), 0x4243, 1, filled(pool, 3000, 3), {}, &big));
  REQUIRE(n.run_until([&] { return p1.done && p2.done && big.done; }, seconds(2)));
  CHECK_EQ(a.net.pings_waiting(), 0u);
  for (auto* p : {&p1, &p2, &big}) {
    REQUIRE(p->c.status.has_value());
    CHECK(p->c.status->source == io::ipv6_address::mapped(addr(2)));
    CHECK(!p->c.status->truncated);
    CHECK(p->c.status->rtt > duration{});
    CHECK(p->c.status->rtt < milliseconds(10));
  }
  CHECK_EQ(p1.c.status->identifier, 0x4242);
  CHECK_EQ(p1.c.status->sequence, 1);
  CHECK_EQ(p2.c.status->sequence, 2);
  CHECK_EQ(big.c.status->identifier, 0x4243);
  REQUIRE(p1.c.status->size == 56u);
  REQUIRE(big.c.status->size == 3000u);
  const auto w1 = filled(pool, 56, 1);
  CHECK(std::memcmp(p1.c.buffer.bytes().data(), w1.bytes().data(), 56) == 0);
  p1.c.buffer.reset();
  const auto w3 = filled(pool, 3000, 3);
  CHECK(std::memcmp(big.c.buffer.bytes().data(), w3.bytes().data(), 3000) == 0);
  CHECK_EQ(b.net.stats().icmp_echo, 3u);
  CHECK(a.net.stats().fragments_sent >= 3u);
  CHECK(b.net.stats().fragments_sent >= 3u);
}

TEST_CASE("netstack-ipv4: a ping takes only the reply with its identifier and sequence from "
          "its destination; without one it ends with its token") {
  sim_network n(62);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  fixed_buffer_pool<2048, 4> pool;
  io::cancel_source stop;
  pinged p;
  n.ex.spawn(ping_into(h.net, addr(99), 5, 9, filled(pool, 12, 4), stop.token(), &p));
  advance(n, milliseconds(2));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(2));
  REQUIRE(peer.count(ethernet::type_ipv4, ip::proto::icmp, ip::icmp::echo_request) == 1u);
  const std::vector<std::byte> data(12, std::byte{0x11});
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, icmp_echo_reply(6, 9, data)));
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, icmp_echo_reply(5, 8, data)));
  advance(n, milliseconds(5));
  CHECK(!p.done);
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, icmp_echo_reply(5, 9, data)));
  REQUIRE(n.run_until([&] { return p.done; }, seconds(1)));
  REQUIRE(p.c.status.has_value());
  CHECK(p.c.status->source == io::ipv6_address::mapped(addr(99)));
  CHECK(p.c.buffer.bytes()[0] == std::byte{0x11});
  // To another address the reply from 10.0.0.99 is not taken; the token ends the wait.
  pinged q;
  n.ex.spawn(ping_into(h.net, addr(98), 5, 9, filled(pool, 12, 4), stop.token(), &q));
  advance(n, milliseconds(2));
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, icmp_echo_reply(5, 9, data)));
  advance(n, seconds(3));
  CHECK(!q.done);
  CHECK_EQ(h.net.pings_waiting(), 1u);
  stop.request_cancel();
  REQUIRE(n.run_until([&] { return q.done; }, seconds(1)));
  REQUIRE(!q.c.status.has_value());
  CHECK(q.c.status.error() == io::error::canceled);
  CHECK_EQ(h.net.pings_waiting(), 0u);
  // An awaiter kept past its wait is out of the list when the wait ends, answered or not.
  io::cancel_source stop2;
  pinged held, held2;
  std::size_t waiting = 9, waiting2 = 9;
  n.ex.spawn(ping_held(h.net, addr(99), 5, 10, filled(pool, 12, 4), {}, &held, &waiting));
  advance(n, milliseconds(2));
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, icmp_echo_reply(5, 10, data)));
  REQUIRE(n.run_until([&] { return held.done; }, seconds(1)));
  CHECK(held.c.status.has_value());
  CHECK_EQ(waiting, 0u);
  n.ex.spawn(
      ping_held(h.net, addr(99), 5, 11, filled(pool, 12, 4), stop2.token(), &held2, &waiting2));
  advance(n, milliseconds(2));
  stop2.request_cancel();
  REQUIRE(n.run_until([&] { return held2.done; }, seconds(1)));
  CHECK(!held2.c.status.has_value());
  CHECK_EQ(waiting2, 0u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: ping fails early without an address or a route, or when too long") {
  sim_network n(63);
  auto& unconfigured = n.add_host(3, false);
  auto& h = n.add_host(2); // no gateway
  fixed_buffer_pool<2048, 2> pool;
  pinged a, b, c;
  n.ex.spawn(ping_into(unconfigured.net, addr(2), 1, 1, filled(pool, 8, 0), {}, &a));
  n.ex.spawn(ping_into(h.net, io::ipv4_address::from_octets(192, 0, 2, 1), 1, 1, filled(pool, 8, 0),
                       {}, &b));
  std::vector<std::byte> huge(65520);
  auto hl = lease::borrow(huge);
  hl.append(65520);
  n.ex.spawn(ping_into(h.net, addr(1), 1, 1, std::move(hl), {}, &c));
  REQUIRE(n.run_until([&] { return a.done && b.done && c.done; }, milliseconds(1)));
  CHECK(a.c.status.error() == io::error::address_unavailable);
  CHECK(b.c.status.error() == io::error::network_unreachable);
  CHECK(c.c.status.error() == io::error::message_too_long);
}
