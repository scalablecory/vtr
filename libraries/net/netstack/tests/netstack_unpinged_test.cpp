// netstack_unpinged_test: a program that never pings, so it links none of the echo code
// (netstack_unpinged_linked forbids it): ICMP errors still reach its UDP sockets and TCP
// connections (RFC 1122 4.1.3.3 and 4.2.3.9). The IPv6 half is netstack_unpinged6_test.cpp.
#include "ipv4_test.hpp"

namespace {
// An ICMP port unreachable from 10.0.0.99 quoting the IPv4 packet that `frame` carries.
std::vector<std::byte> unreachable_about(const std::vector<std::byte>& frame,
                                         io::mac_address to_mac, io::ipv4_address to) {
  std::vector<std::byte> body(8 + 28);
  body[0] = std::byte{ip::icmp::dest_unreachable};
  body[1] = std::byte{ip::icmp::port_unreachable};
  std::memcpy(body.data() + 8, frame.data() + 14, 28);
  store_be16(body.data() + 2, ip::checksum(body));
  return ipv4_frame(to_mac, to, ip::proto::icmp, body);
}
// The last IPv4 frame of protocol `proto` that the peer captured.
std::vector<std::byte> last_of(const raw_peer& peer, std::uint8_t proto) {
  std::vector<std::byte> last;
  for (const auto& f : peer.captured)
    if (f.size() >= 42 && load_be16(f.data() + 12) == ethernet::type_ipv4 &&
        std::to_integer<std::uint8_t>(f[23]) == proto)
      last = f;
  return last;
}
} // namespace

TEST_CASE("netstack-unpinged: a port unreachable reaches the UDP socket whose datagram it "
          "quotes in a program that never pings") {
  sim_network n(41);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  auto s = h.net.udp_bind(4444);
  n.ex.spawn(send_one(s, {addr(99), 9}));
  REQUIRE(n.run_until([&] { return !last_of(peer, ip::proto::udp).empty(); }, seconds(1)));
  peer.send(unreachable_about(last_of(peer, ip::proto::udp), h.port.mac(), addr(2)));
  advance(n, milliseconds(5));
  const auto e = s.take_error();
  REQUIRE(e.has_value());
  CHECK_EQ(e->type, ip::icmp::dest_unreachable);
  CHECK_EQ(e->code, ip::icmp::port_unreachable);
  CHECK(e->destination == (io::ipv4_endpoint{addr(99), 9}));
  CHECK_EQ(h.net.stats().icmp_errors_ignored, 0u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-unpinged: a port unreachable ends a TCP connect as refused in a program "
          "that never pings") {
  sim_network n(42);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(h.port.mac(), addr(2)));
  advance(n, milliseconds(1));
  io::error result = io::error::io_failure;
  n.ex.spawn(connect_expect(h.net, {addr(99), 80}, &result));
  REQUIRE(n.run_until([&] { return !last_of(peer, ip::proto::tcp).empty(); }, seconds(1)));
  peer.send(unreachable_about(last_of(peer, ip::proto::tcp), h.port.mac(), addr(2)));
  REQUIRE(n.run_until([&] { return result != io::error::io_failure; }, seconds(1)));
  CHECK_EQ(result, io::error::connection_refused);
  CHECK_EQ(h.net.stats().icmp_errors_ignored, 0u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-unpinged: an ICMP error quoting an echo request is ignored in a program "
          "that never pings") {
  sim_network n(43);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  std::byte quoted[28]{};
  quoted[0] = std::byte{0x45};
  store_be16(quoted + 2, 28);
  quoted[8] = std::byte{64};
  quoted[9] = std::byte{ip::proto::icmp};
  store_be32(quoted + 12, addr(2).value);
  store_be32(quoted + 16, addr(99).value);
  quoted[20] = std::byte{ip::icmp::echo_request};
  std::vector<std::byte> body(8 + sizeof quoted);
  body[0] = std::byte{ip::icmp::dest_unreachable};
  body[1] = std::byte{ip::icmp::host_unreachable};
  std::memcpy(body.data() + 8, quoted, sizeof quoted);
  store_be16(body.data() + 2, ip::checksum(body));
  peer.send(ipv4_frame(h.port.mac(), addr(2), ip::proto::icmp, body));
  advance(n, milliseconds(5));
  CHECK_EQ(h.net.stats().icmp_errors_received, 1u);
  CHECK_EQ(h.net.stats().icmp_errors_ignored, 1u);
}
