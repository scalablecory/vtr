// netstack_ipv4_test: IGMP and address defence; ARP and address conflicts (RFC 5227); IGMP
// (RFC 2236, RFC 1112) (see ipv4_test.hpp).
#include "ipv4_test.hpp"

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
