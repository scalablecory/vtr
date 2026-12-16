// netstack_ipv4_test: address defence; ARP and address conflicts (RFC 5227) (see
// ipv4_test.hpp).
#include "ipv4_test.hpp"

#include <vtr/net/host_adapters.hpp>

// --- address defence ------------------------------------------------------------------------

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

TEST_CASE("netstack-ipv4: two probe series on one stack: neither reads nor ends the other's") {
  sim_network n(36);
  net::stack& st = n.add_host(2, false).net;
  raw_peer peer(n.seg);
  const io::ipv4_address other = addr(60);
  net::probe_series first(st);
  net::probe_series second(st);
  // The first prober's series sees a conflict; the second has not started and reads none,
  // and is told the stack's series is another's.
  first.probe(probed);
  advance(n, milliseconds(1));
  peer.send(peer_arp(ethernet::arp_op::request, {}, probed));
  advance(n, milliseconds(1));
  CHECK(first.conflict());
  CHECK(!first.taken());
  CHECK(!second.conflict());
  CHECK(second.taken());
  // Ending the second (it holds no series) leaves the first's running.
  second.done();
  CHECK(st.probing() == probed);
  CHECK(first.conflict());
  // The second starts its own: it replaces the first's, whose verdict no longer stands
  // and which is told so; the second's begins clean.
  second.probe(other);
  CHECK(first.taken());
  CHECK(!first.conflict());
  CHECK(!second.conflict());
  // The first ending its series ends nothing of the second's.
  first.done();
  CHECK(st.probing() == other);
  peer.send(peer_arp(ethernet::arp_op::reply, other, addr(99)));
  advance(n, milliseconds(1));
  CHECK(second.conflict());
  second.done();
  CHECK(st.probing().is_any());
  CHECK(!first.taken());
  CHECK(!second.taken());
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
  auto listener = h.net.tcp_listen(80);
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
