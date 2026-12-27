// netstack_ipv4_test: ICMP errors to sockets and connections; ICMP replies, broadcast forms
// and redirects; echo requests (see ipv4_test.hpp).
#include "ipv4_test.hpp"

// --- ICMP errors to sockets and connections ----------------------------------------------

TEST_CASE("netstack-ipv4: port unreachable reaches the sending UDP socket") {
  sim_network n(16);
  auto& a = n.add_host(1);
  auto& b = n.add_host(2);
  fixed_buffer_pool<2048, 8> pool;
  auto s = a.net.udp_bind(4444);
  n.ex.spawn(send_to_closed(s, pool, {addr(2), 9999}));
  REQUIRE(n.run_until([&] { return b.net.stats().icmp_errors_sent == 1; }, seconds(2)));
  REQUIRE(n.run_until([&] { return a.net.stats().icmp_errors_received == 1; }, seconds(1)));
  auto e = s.take_error();
  REQUIRE(e.has_value());
  CHECK_EQ(e->type, ip::icmp::dest_unreachable);
  CHECK_EQ(e->code, ip::icmp::port_unreachable);
  CHECK(e->destination == (io::ipv4_endpoint{addr(2), 9999}));
  CHECK(!s.take_error().has_value());
  // Broadcast to a closed port: no error (RFC 1122 3.2.2).
  n.ex.spawn(send_to_closed(s, pool, {io::ipv4_address::broadcast(), 9999}));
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
  io::cancel_source stop;
  std::vector<io::ipv4_address> got;
  n.ex.spawn(destinations(s, &got, stop.token()));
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
  n.ex.spawn(send_one(s, {far, 9}));
  n.ex.spawn(send_one(s, {io::ipv4_address::from_octets(255, 255, 255, 255), 9}));
  n.ex.spawn(send_one(s, {io::ipv4_address::from_octets(10, 0, 0, 255), 9}));
  n.ex.spawn(send_one(s, {io::ipv4_address::from_octets(224, 0, 0, 251), 9}));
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

// --- a failed address resolution (RFC 1122 2.3.2.1, 3.2.2.1) -------------------------------

TEST_CASE("netstack-ipv4: a failed address resolution ends a waiting ping with host_unreachable "
          "within the resolution's bound") {
  sim_network n(64);
  auto& h = n.add_host(2); // nobody has 10.0.0.77
  fixed_buffer_pool<2048, 2> pool;
  const ethernet::neighbor_cache<16>::config arp{};
  const duration bound = arp.retry * (std::int64_t{arp.max_retries} + 1); // its requests
  pinged p, other;
  const auto began = n.ex.now();
  n.ex.spawn(ping_into(h.net, addr(77), 1, 1, filled(pool, 8, 0), {}, &p));
  advance(n, bound - milliseconds(100));
  CHECK(!p.done); // still asking
  CHECK_EQ(h.net.pings_waiting(), 1u);
  REQUIRE(n.run_until([&] { return p.done; }, bound));
  CHECK(n.ex.now() - began <= bound + milliseconds(100));
  REQUIRE(!p.c.status.has_value());
  CHECK(p.c.status.error() == io::error::host_unreachable);
  CHECK(!p.c.buffer.empty()); // the lease comes back
  CHECK_EQ(h.net.pings_waiting(), 0u);
  CHECK_EQ(h.net.stats().icmp_errors_received, 0u); // the stack's own, not one received
  // The next ping asks again, and fails again.
  n.ex.spawn(ping_into(h.net, addr(77), 1, 2, filled(pool, 8, 0), {}, &other));
  REQUIRE(n.run_until([&] { return other.done; }, bound + milliseconds(100)));
  REQUIRE(!other.c.status.has_value());
  CHECK(other.c.status.error() == io::error::host_unreachable);
}

namespace {
task<void> send_lease(net::udp_socket& s, lease data, io::ipv4_endpoint to) {
  (void)co_await s.send_to(std::move(data), to);
}
} // namespace

TEST_CASE("netstack-ipv4: a failed address resolution is a UDP socket's error, host unreachable") {
  sim_network n(65);
  auto& h = n.add_host(2);
  fixed_buffer_pool<2048, 2> pool;
  auto s = h.net.udp_bind(4444);
  n.ex.spawn(send_to_closed(s, pool, {addr(77), 53}));
  advance(n, seconds(3));
  CHECK(!s.take_error().has_value()); // still asking (four requests, a second apart)
  advance(n, seconds(2));
  const auto e = s.take_error();
  REQUIRE(e.has_value());
  CHECK_EQ(e->type, ip::icmp::dest_unreachable);
  CHECK_EQ(e->code, ip::icmp::host_unreachable);
  CHECK(e->destination == (io::ipv4_endpoint{addr(77), 53}));
  CHECK(e->reporter == addr(2));  // the stack itself
  CHECK_EQ(pool.available(), 2u); // the datagram's frame is not held
  CHECK_EQ(h.net.stats().icmp_errors_ignored, 0u);
  // A datagram in fragments: only the first quotes the UDP header, so only it is reported
  // (a later one's data would be read as ports, and the error ignored).
  std::vector<std::byte> big(3000);
  auto bl = lease::borrow(big);
  bl.append(3000);
  n.ex.spawn(send_lease(s, std::move(bl), {addr(76), 53}));
  advance(n, seconds(5));
  REQUIRE(h.net.stats().fragments_sent >= 3u);
  const auto again = s.take_error();
  REQUIRE(again.has_value());
  CHECK(again->destination == (io::ipv4_endpoint{addr(76), 53}));
  CHECK_EQ(h.net.stats().icmp_errors_ignored, 0u);
}

namespace {
// Destination unreachable (`code`) from 10.0.0.99 quoting the echo request in `frame`, its
// sequence `seq`.
std::vector<std::byte> unreachable_about(const std::vector<std::byte>& frame,
                                         io::mac_address to_mac, io::ipv4_address to,
                                         std::uint16_t seq,
                                         std::uint8_t code = ip::icmp::host_unreachable) {
  std::vector<std::byte> body(8 + 28);
  body[0] = std::byte{ip::icmp::dest_unreachable};
  body[1] = std::byte{code};
  std::memcpy(body.data() + 8, frame.data() + 14, 28);
  store_be16(body.data() + 8 + 20 + 6, seq); // the quoted sequence number
  store_be16(body.data() + 2, ip::checksum(body));
  return ipv4_frame(to_mac, to, ip::proto::icmp, body);
}
} // namespace

TEST_CASE("netstack-ipv4: a host unreachable received ends only the ping it quotes") {
  sim_network n(66);
  auto& host = n.add_host(2);
  const io::mac_address mac = host.port.mac();
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(mac, addr(2)));
  advance(n, milliseconds(1));
  fixed_buffer_pool<2048, 3> pool; // one lease for each ping, kept with its result
  io::cancel_source stop;
  pinged p, q;
  n.ex.spawn(ping_into(host.net, addr(99), 5, 9, filled(pool, 12, 4), stop.token(), &p));
  advance(n, milliseconds(2));
  const std::vector<std::byte>* request = first_icmp(peer, ip::icmp::echo_request);
  REQUIRE(request != nullptr);
  const std::vector<std::byte> sent = *request;
  peer.send(unreachable_about(sent, mac, addr(2), 8)); // another sequence
  advance(n, milliseconds(5));
  CHECK(!p.done);
  peer.send(unreachable_about(sent, mac, addr(2), 9));
  REQUIRE(n.run_until([&] { return p.done; }, seconds(1)));
  REQUIRE(!p.c.status.has_value());
  CHECK(p.c.status.error() == io::error::host_unreachable);
  CHECK_EQ(host.net.pings_waiting(), 0u);
  // With no ping waiting, the error is ignored.
  const auto ignored = host.net.stats().icmp_errors_ignored;
  peer.send(unreachable_about(sent, mac, addr(2), 9));
  advance(n, milliseconds(5));
  CHECK_EQ(host.net.stats().icmp_errors_ignored, ignored + 1);
  // A ping to another address is not ended by it.
  n.ex.spawn(ping_into(host.net, addr(98), 5, 9, filled(pool, 12, 4), stop.token(), &q));
  advance(n, milliseconds(2));
  peer.send(unreachable_about(sent, mac, addr(2), 9));
  advance(n, milliseconds(5));
  CHECK(!q.done);
  stop.request_cancel();
  REQUIRE(n.run_until([&] { return q.done; }, seconds(1)));
  CHECK(q.c.status.error() == io::error::canceled);
  // Net unreachable: the ping ends with network_unreachable.
  pinged r;
  n.ex.spawn(ping_into(host.net, addr(99), 5, 9, filled(pool, 12, 4), {}, &r));
  advance(n, milliseconds(2));
  peer.send(unreachable_about(sent, mac, addr(2), 9, ip::icmp::net_unreachable));
  REQUIRE(n.run_until([&] { return r.done; }, seconds(1)));
  REQUIRE(!r.c.status.has_value());
  CHECK(r.c.status.error() == io::error::network_unreachable);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}

TEST_CASE("netstack-ipv4: an error quoting another protocol's packet with a ping's identifier "
          "and sequence leaves the ping waiting") {
  sim_network n(67);
  auto& host = n.add_host(2);
  const io::mac_address mac = host.port.mac();
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  peer.send(arp_reply_to(mac, addr(2)));
  advance(n, milliseconds(1));
  fixed_buffer_pool<2048, 1> pool;
  io::cancel_source stop;
  pinged p;
  n.ex.spawn(ping_into(host.net, addr(99), 5, 9, filled(pool, 12, 4), stop.token(), &p));
  advance(n, milliseconds(2));
  const std::vector<std::byte>* request = first_icmp(peer, ip::icmp::echo_request);
  REQUIRE(request != nullptr);
  std::vector<std::byte> other = *request;
  other[14 + 9] = std::byte{132}; // the quoted header's protocol: SCTP, the bytes after it kept
  std::vector<std::byte> reply = *request;
  reply[14 + 20] = std::byte{ip::icmp::echo_reply}; // an ICMP message, but no request
  const auto ignored = host.net.stats().icmp_errors_ignored;
  peer.send(unreachable_about(other, mac, addr(2), 9));
  peer.send(unreachable_about(reply, mac, addr(2), 9));
  advance(n, milliseconds(5));
  CHECK(!p.done);
  CHECK_EQ(host.net.stats().icmp_errors_ignored, ignored + 2);
  stop.request_cancel();
  REQUIRE(n.run_until([&] { return p.done; }, seconds(1)));
  CHECK(p.c.status.error() == io::error::canceled);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}
