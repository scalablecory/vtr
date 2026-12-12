// netstack_ipv6_test: the group table, address lifetimes and sources (the phase 9 review's
// cases; see ipv6_test.hpp).
#include "ipv6_test.hpp"

// --- group table, address lifetimes and sources (phase 9 review) -------------------------------

namespace {
io::ipv6_address app_group(std::uint16_t i) {
  return io::ipv6_address::from_groups(0xff05, 0, 0, 0, 0, 0, 0, 0x500 + i);
}
// Whether the host answers an echo request sent to group `g` (it listens to it).
bool listens(lab& t, const io::ipv6_address& g, std::uint16_t id) {
  const auto before = t.h.net.ipv6_stats()->echo_replies;
  t.peer.send(icmp6_frame(mcast_mac(g), peer_ll, g, echo_msg(id, 1), 64));
  advance(t.n, milliseconds(1));
  return t.h.net.ipv6_stats()->echo_replies > before;
}
io::ipv6_address static_addr(std::uint16_t i) {
  return io::ipv6_address::from_groups(0x2001, 0xdb8, 1, 0, 0, 0, 0, 0xa0 + i);
}
} // namespace

TEST_CASE("netstack-ipv6: a join that finds only a leaving entry free fails and is counted; "
          "once the leave's reports are sent it succeeds") {
  lab t;
  REQUIRE(t.link_local_up());
  // Eight entries: four solicited-node groups (the link-local and three static addresses)
  // and the four the application may join (ipv6_groups).
  for (std::uint16_t i = 0; i < 3; ++i)
    REQUIRE(t.h.net.add_ipv6_address(static_addr(i), 64));
  for (std::uint16_t i = 0; i < 4; ++i)
    REQUIRE(t.h.net.join_group6(app_group(i)));
  advance(t.n, seconds(3));
  t.h.net.leave_group6(app_group(0)); // its entry stays, leaving, for the leave's reports
  const auto g = app_group(100);
  CHECK(!t.h.net.join_group6(g));
  CHECK(!listens(t, g, 1));
  CHECK_EQ(t.h.net.ipv6_stats()->groups_full, 1u);
  advance(t.n, seconds(5)); // the leave's reports done: the entry is free
  CHECK(t.h.net.join_group6(g));
  CHECK(listens(t, g, 2));
}

TEST_CASE("netstack-ipv6: the application joins at most ipv6_groups groups; a new address "
          "still gets its solicited-node group and DAD") {
  lab t;
  REQUIRE(t.link_local_up());
  for (std::uint16_t i = 0; i < 4; ++i)
    REQUIRE(t.h.net.join_group6(app_group(i)));
  CHECK(!t.h.net.join_group6(app_group(4)));
  CHECK(!listens(t, app_group(4), 1));
  CHECK(t.h.net.join_group6(app_group(0))); // a group already joined: counted, no entry
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), ra_msg({prefix_opt{}})));
  advance(t.n, milliseconds(1));
  const auto* g = find_address(t.h, false);
  REQUIRE(g != nullptr);
  REQUIRE(g->state == net::v6::address_state::tentative);
  const io::ipv6_address addr = g->address;
  // Another node's DAD for the same address reaches us through its solicited-node group.
  const auto sn = io::ipv6_address::solicited_node(addr);
  t.peer.send(icmp6_frame(mcast_mac(sn), io::ipv6_address::any(), sn, ns_msg(addr, false)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->dad_duplicates, 1u);
  CHECK(t.h.net.find_ipv6_address(addr) == nullptr); // the next identifier tried instead
}

TEST_CASE("netstack-ipv6: joins are counted: a group stays joined until its last leave") {
  lab t;
  REQUIRE(t.link_local_up());
  const auto g = app_group(7);
  for (int i = 0; i < 3; ++i)
    REQUIRE(t.h.net.join_group6(g));
  t.h.net.leave_group6(g);
  t.h.net.leave_group6(g);
  CHECK(listens(t, g, 1));
  t.h.net.leave_group6(g);
  CHECK(!listens(t, g, 2));
}

TEST_CASE("netstack-ipv6: a SLAAC address whose every identifier is a duplicate is removed "
          "with its valid lifetime; the prefix forms an address again later "
          "(RFC 4862 5.4.5, 5.5.4)") {
  lab t;
  REQUIRE(t.link_local_up());
  prefix_opt p;
  p.valid = 60;
  p.preferred = 30;
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), ra_msg({p})));
  advance(t.n, milliseconds(1));
  io::ipv6_address last;
  for (int i = 0; i < 4; ++i) {
    REQUIRE(t.n.run_until(
        [&] {
          const auto* g = find_address(t.h, false);
          return g && g->state == net::v6::address_state::tentative &&
                 dad_solicitations(t.peer, g->address) > 0;
        },
        seconds(5)));
    last = find_address(t.h, false)->address;
    t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                            io::ipv6_address::all_nodes(), na_msg(last, false, true)));
    advance(t.n, milliseconds(1));
  }
  advance(t.n, seconds(2));
  REQUIRE(t.h.net.find_ipv6_address(last) != nullptr);
  CHECK(t.h.net.find_ipv6_address(last)->state == net::v6::address_state::duplicate);
  CHECK_EQ(t.h.net.ipv6_stats()->dad_duplicates, 4u);
  advance(t.n, seconds(60)); // past the valid lifetime
  CHECK(t.h.net.find_ipv6_address(last) == nullptr);
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), ra_msg({p})));
  advance(t.n, milliseconds(1));
  CHECK(find_address(t.h, false) != nullptr);
}

TEST_CASE("netstack-ipv6: a datagram fragmented towards a neighbor being resolved is refused "
          "whole when its fragments do not fit the queue, queued whole when they do") {
  lab t;
  REQUIRE(t.link_local_up());
  fixed_buffer_pool<16384, 2> pool;
  auto sock = t.h.net.udp6_bind(5000);
  REQUIRE(sock.has_value());
  // Seven fragments; the resolution queue holds four: refused, resolution started.
  auto r = send6(*sock, pool, {peer_ll, 4000}, 9000);
  r.buffer.reset();
  REQUIRE(!r.status.has_value());
  CHECK(r.status.error() == io::error::no_buffer_space);
  CHECK_EQ(t.h.net.ipv6_stats()->fragments_unqueued, 1u);
  advance(t.n, milliseconds(1));
  CHECK(!solicitations(t.peer, peer_ll).empty());
  CHECK(packets(t.peer, v6::next::fragment).empty()); // no part of it went out
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), na_msg(peer_ll, true, true)));
  advance(t.n, milliseconds(1));
  r = send6(*sock, pool, {peer_ll, 4000}, 9000); // resolved: all of it
  r.buffer.reset();
  REQUIRE(r.status.has_value());
  advance(t.n, milliseconds(5));
  CHECK_EQ(packets(t.peer, v6::next::fragment).size(), 7u);
  // Another neighbor, three fragments: they fit, and all go once it answers.
  const auto other = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x98);
  r = send6(*sock, pool, {other, 4000}, 3500);
  r.buffer.reset();
  REQUIRE(r.status.has_value());
  advance(t.n, milliseconds(1));
  t.peer.send(icmp6_frame(t.mac(), other, t.ll(), na_msg(other, true, true)));
  advance(t.n, milliseconds(5));
  CHECK_EQ(packets(t.peer, v6::next::fragment).size(), 10u);
  CHECK_EQ(t.h.net.ipv6_stats()->pending_dropped, 0u);
}

TEST_CASE("netstack-ipv6: an IPv6 connection's black hole lowers its own estimate to 1280, no "
          "IPv4 one") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  fixed_buffer_pool<2048, 16> pool;
  auto l = t.h.net.tcp6_listen(90);
  REQUIRE(l.has_value());
  net::tcp6_stream keep;
  auto seg = open_unacked(t, *l, pool, 4000, &keep); // the peer never acknowledges data
  REQUIRE(seg.size() > 1400u);
  REQUIRE(t.h.net.path_mtu(io::ipv4_address{}) == 1500);
  const std::size_t mark = t.peer.captured.size();
  advance(t.n, seconds(30));
  REQUIRE(t.h.net.stats().path_mtu_black_holes >= 1u);
  CHECK_EQ(t.h.net.path_mtu(io::ipv4_address{}), 1500);
  CHECK_EQ(t.h.net.stats().path_mtu_lowered, 0u);
  CHECK_EQ(t.h.net.ipv6_path_mtu(peer_ll), 1280);
  // The segments resent after it fit the IPv6 minimum (TCP itself drops to 536 bytes).
  std::size_t smaller = 0;
  for (const auto& p : packets(t.peer, v6::next::tcp, mark))
    smaller += p.size() > v6::header_size + 20u && p.size() <= 1280u ? 1 : 0;
  CHECK(smaller > 0u);
  keep.close();
}

TEST_CASE("netstack-ipv6: losing the IPv4 address to a conflict leaves IPv6 connections up") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  fixed_buffer_pool<2048, 16> pool;
  auto l = t.h.net.tcp6_listen(90);
  REQUIRE(l.has_value());
  net::tcp6_stream keep;
  auto seg = open_unacked(t, *l, pool, 4000, &keep);
  REQUIRE(!seg.empty());
  const auto own4 = io::ipv4_address::from_octets(10, 0, 0, 2);
  auto claim = [&] { // another host claims our IPv4 address (RFC 5227 2.4)
    std::vector<std::byte> arp(60);
    ethernet::write(arp, {io::mac_address::broadcast(), peer_mac, ethernet::type_arp});
    ethernet::write_arp(std::span(arp).subspan(14),
                        {ethernet::arp_op::request, peer_mac, own4, {}, own4});
    t.peer.send(arp);
  };
  const std::size_t mark = t.peer.captured.size();
  claim();
  advance(t.n, seconds(1));
  claim();
  advance(t.n, milliseconds(10));
  REQUIRE(t.h.net.address_lost());
  std::size_t resets = 0;
  for (auto& p : packets(t.peer, v6::next::tcp, mark))
    resets += (std::to_integer<int>(p[v6::header_size + 13]) & tcp::flag::rst) ? 1 : 0;
  CHECK_EQ(resets, 0u);
  keep.close();
}

TEST_CASE("netstack-ipv6: a connection on a removed address ends; nothing is sent from the "
          "address again (RFC 4862 5.5.4)") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  const auto a = io::ipv6_address::from_groups(0x2001, 0xdb8, 1, 0, 0, 0, 0, 7);
  REQUIRE(t.h.net.add_ipv6_address(a, 64));
  advance(t.n, seconds(3)); // DAD passes
  REQUIRE(t.h.net.find_ipv6_address(a)->usable());
  fixed_buffer_pool<2048, 16> pool;
  auto l = t.h.net.tcp6_listen(90);
  REQUIRE(l.has_value());
  net::tcp6_stream keep;
  t.n.ex.spawn(accept_and_send(*l, pool, 6000, &keep));
  auto frame_to = [&](const tcp::segment& s) {
    std::vector<std::byte> seg(tcp::header_length(s));
    tcp::write(seg, s, {}, {}, true);
    store_be16(seg.data() + 16, 0);
    store_be16(seg.data() + 16, ip::checksum_fold(ip::checksum_add(
                                    v6::pseudo_header_sum(peer_ll, a, v6::next::tcp,
                                                          static_cast<std::uint32_t>(seg.size())),
                                    seg)));
    return ipv6_frame(t.mac(), peer_ll, a, v6::next::tcp, seg, 64);
  };
  const std::size_t mark = t.peer.captured.size();
  tcp::segment syn;
  syn.source_port = 4000;
  syn.destination_port = 90;
  syn.sequence = {1000};
  syn.flags = tcp::flag::syn;
  syn.window = 65535;
  syn.mss = 1440;
  t.peer.send(frame_to(syn));
  advance(t.n, milliseconds(1));
  auto synack = packets(t.peer, v6::next::tcp, mark);
  REQUIRE(synack.size() == 1u);
  auto sa = tcp::parse(std::span(synack[0]).subspan(v6::header_size), {}, {}, false);
  REQUIRE(sa.has_value());
  tcp::segment ack = syn;
  ack.sequence = {1001};
  ack.acknowledgment = sa->sequence + 1;
  ack.flags = tcp::flag::ack;
  ack.mss = 0;
  t.peer.send(frame_to(ack));
  advance(t.n, milliseconds(5));
  REQUIRE(t.h.net.remove_ipv6_address(a));
  const std::size_t after = t.peer.captured.size();
  advance(t.n, seconds(5)); // where retransmissions would go
  std::size_t from_removed = 0;
  for (auto& p : packets(t.peer, v6::next::tcp, after))
    from_removed += v6::read_address(p.data() + 8) == a ? 1 : 0;
  CHECK_EQ(from_removed, 0u);
  keep.close();
}

TEST_CASE("netstack-ipv6: a reset, unaccepted connection's 4-tuple answers a stray segment "
          "with a reset and a new SYN with a SYN-ACK (RFC 9293 3.10.7.1)") {
  lab t;
  auto l = t.h.net.tcp6_listen(80);
  REQUIRE(l.has_value());
  REQUIRE(t.link_local_up());
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), ns_msg(t.ll(), true)));
  advance(t.n, milliseconds(1));
  std::size_t from = t.peer.captured.size();
  send_tcp6(t, syn6(41001));
  auto out = tcp6_to(t.peer, 41001, from);
  REQUIRE(out.size() == 1u);
  send_tcp6(t, ack6(41001, tcp::seq{7001}, out[0].sequence + 1)); // established, queued
  tcp::segment rst = ack6(41001, tcp::seq{7001}, out[0].sequence + 1);
  rst.flags = tcp::flag::rst;
  send_tcp6(t, rst); // closed; it stays in the backlog until accepted
  from = t.peer.captured.size();
  send_tcp6(t, ack6(41001, tcp::seq{7001}, out[0].sequence + 1)); // a stray segment
  auto reset = tcp6_to(t.peer, 41001, from);
  REQUIRE(reset.size() == 1u);
  CHECK(reset[0].has(tcp::flag::rst));
  from = t.peer.captured.size();
  tcp::segment syn = syn6(41001);
  syn.sequence = tcp::seq{900000};
  send_tcp6(t, syn); // the client's next connection from the same port
  auto again = tcp6_to(t.peer, 41001, from);
  REQUIRE(again.size() == 1u);
  CHECK(again[0].has(tcp::flag::syn));
}

TEST_CASE("netstack-ipv6: a first fragment's chain error draws the walk's own parameter "
          "problem, or none for an option to discard silently (RFC 8200 4, 4.2, 4.5)") {
  fixed_buffer_pool<2048, 8> rpool;
  lab t;
  t.h.net.enable_reassembly(rpool);
  REQUIRE(t.link_local_up());
  introduce(t);
  std::vector<std::byte> data(16, std::byte{0});
  // An unrecognized next header in the fragment header: code 1, pointing at that field.
  t.peer.send(frag_frame(t, 253, 0, true, 11, data));
  // A hop-by-hop header after the fragment header: code 1, pointing at the same field.
  t.peer.send(frag_frame(t, v6::next::hop_by_hop, 0, true, 12, data));
  advance(t.n, milliseconds(1));
  auto pp = t.peer.icmp(icmp6::type::parameter_problem);
  REQUIRE(pp.size() == 2u);
  for (const auto& p : pp) {
    CHECK_EQ(std::to_integer<int>(p.upper[1]), int{v6::param::unrecognized_next_header});
    CHECK_EQ(load_be32(p.upper.data() + 4), 40u); // the fragment header's first byte
  }
  // Destination options with an unknown option of action 01: discarded silently.
  std::vector<std::byte> opts(16, std::byte{0});
  opts[0] = std::byte{v6::next::icmp6};
  opts[2] = std::byte{0x47}; // action 01
  opts[3] = std::byte{4};
  opts[8] = std::byte{icmp6::type::echo_request}; // not an error: errors are not answered
  t.peer.send(frag_frame(t, v6::next::destination, 0, true, 13, opts));
  // Behind it an option of action 10 draws code 2, its pointer past the fragment header.
  opts[2] = std::byte{0x87};
  t.peer.send(frag_frame(t, v6::next::destination, 0, true, 14, opts));
  advance(t.n, milliseconds(1));
  pp = t.peer.icmp(icmp6::type::parameter_problem);
  CHECK_EQ(t.h.net.ipv6_stats()->parameter_problems, 4u);
  REQUIRE(pp.size() == 3u);
  CHECK_EQ(std::to_integer<int>(pp[2].upper[1]), int{v6::param::unrecognized_option});
  CHECK_EQ(load_be32(pp[2].upper.data() + 4), 40u + 8u + 2u);
}

TEST_CASE("netstack-ipv6: a fragment header inside a reassembled packet drops it without an "
          "error") {
  fixed_buffer_pool<2048, 8> rpool;
  lab t;
  t.h.net.enable_reassembly(rpool);
  REQUIRE(t.link_local_up());
  introduce(t);
  // The reassembled payload starts with another fragment header (a first fragment; an
  // atomic one would be taken as no fragmentation, RFC 6946).
  std::vector<std::byte> inner(8 + 1200);
  v6::write_fragment_header(inner, v6::next::icmp6, 0, true, 99);
  const auto echo = echo_request(t, 1192);
  std::memcpy(inner.data() + 8, echo.data(), echo.size());
  const auto m = std::span(inner);
  t.peer.send(frag_frame(t, v6::next::fragment, 0, true, 21, m.first(608)));
  t.peer.send(frag_frame(t, v6::next::fragment, 608, false, 21, m.subspan(608)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->reassembled, 1u);
  CHECK_EQ(t.h.net.ipv6_stats()->echo_replies, 0u);
  CHECK_EQ(t.peer.count(icmp6::type::parameter_problem), 0u);
  // Nor does it start a reassembly of its own, to time out.
  advance(t.n, seconds(61));
  CHECK_EQ(t.peer.count(icmp6::type::time_exceeded), 0u);
  CHECK_EQ(t.h.net.ipv6_stats()->reassembly_timeouts, 0u);
}

TEST_CASE("netstack-ipv6: an error about a later fragment is sent whatever its data looks "
          "like (RFC 4443 2.4 (e): only the first fragment shows the ICMPv6 type)") {
  fixed_buffer_pool<2048, 8> rpool;
  lab t;
  t.h.net.enable_reassembly(rpool);
  REQUIRE(t.link_local_up());
  introduce(t);
  // A later fragment of an ICMPv6 packet, M set and a length not a multiple of 8, whose
  // data happens to start with an error type (1, Destination Unreachable).
  std::vector<std::byte> data(601, std::byte{0});
  data[0] = std::byte{icmp6::type::dest_unreachable};
  t.peer.send(frag_frame(t, v6::next::icmp6, 600, true, 31, data));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.peer.count(icmp6::type::parameter_problem), 1u);
}

TEST_CASE("netstack-ipv6: packets from the unspecified or loopback address reach no socket "
          "(RFC 4291 2.5.2, 2.5.3)") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  auto l = t.h.net.tcp6_listen(80);
  REQUIRE(l.has_value());
  const std::size_t from = t.peer.captured.size();
  tcp::segment s = syn6(41002);
  std::vector<std::byte> seg(tcp::header_length(s));
  tcp::write(seg, s, {}, {}, true);
  store_be16(seg.data() + 16, 0);
  store_be16(seg.data() + 16,
             ip::checksum_fold(ip::checksum_add(
                 v6::pseudo_header_sum(io::ipv6_address::any(), t.ll(), v6::next::tcp,
                                       static_cast<std::uint32_t>(seg.size())),
                 seg)));
  t.peer.send(ipv6_frame(t.mac(), io::ipv6_address::any(), t.ll(), v6::next::tcp, seg, 64));
  advance(t.n, milliseconds(1));
  CHECK(packets(t.peer, v6::next::tcp, from).empty());
  auto sock = t.h.net.udp6_bind(2000);
  REQUIRE(sock.has_value());
  fixed_buffer_pool<2048, 4> pool;
  received6 got;
  t.n.ex.spawn(receive6(*sock, pool, &got));
  const auto u = udp6_msg(io::ipv6_address::any(), t.ll(), 1000, 2000, 10);
  t.peer.send(ipv6_frame(t.mac(), io::ipv6_address::any(), t.ll(), v6::next::udp, u, 64));
  const auto loop = io::ipv6_address::from_groups(0, 0, 0, 0, 0, 0, 0, 1);
  const auto u2 = udp6_msg(loop, t.ll(), 1000, 2000, 10);
  t.peer.send(ipv6_frame(t.mac(), loop, t.ll(), v6::next::udp, u2, 64));
  t.peer.send(icmp6_frame(t.mac(), peer_ll, loop, echo_msg(3, 3), 64));
  advance(t.n, milliseconds(1));
  CHECK(!got.done);
  CHECK_EQ(t.h.net.ipv6_stats()->bad_source, 4u);
  CHECK_EQ(t.peer.count(icmp6::type::echo_reply), 0u);
  sock->close();
  advance(t.n, milliseconds(1));
}

TEST_CASE("netstack-ipv6: a destination beyond a router with only a link-local address usable "
          "has no source (RFC 4291 2.5.6)") {
  lab t;
  REQUIRE(t.link_local_up());
  advertise(t, router_ip(1), ra_bare(1800, 0, 0, true));
  REQUIRE(!t.h.net.ipv6_routers()[0].ip.is_any());
  CHECK(t.h.net.ipv6_source_for(remote).is_any());
  CHECK(t.h.net.ipv6_source_for(router_ip(1)) == t.ll()); // the link itself: fine
  fixed_buffer_pool<2048, 4> pool;
  auto sock = t.h.net.udp6_bind(5000);
  REQUIRE(sock.has_value());
  auto r = send6(*sock, pool, {remote, 4000}, 10);
  r.buffer.reset();
  REQUIRE(!r.status.has_value());
  CHECK(r.status.error() == io::error::address_unavailable);
  io::result<net::tcp6_stream> c = std::unexpected(io::error::closed);
  REQUIRE(t.n.run(connect6(t.h.net, {remote, 80}, &c)));
  CHECK(!c.has_value() && c.error() == io::error::address_unavailable);
  REQUIRE(global_up(t)); // with a global address: that one
  CHECK(t.h.net.ipv6_source_for(remote) ==
        io::ipv6_address::from_groups(0x2001, 0xdb8, 1, 0, 0, 0, 0, 2));
}

TEST_CASE("netstack-ipv6: in MLDv1 mode another listener's report cancels ours "
          "(RFC 2710 4, RFC 3810 8.2.1)") {
  lab t;
  joined(t);
  const std::size_t from = t.peer.captured.size();
  t.peer.send(mld_frame(io::ipv6_address::all_nodes(), query_msg({}, 10000, true)));
  advance(t.n, milliseconds(1));
  std::vector<std::byte> v1(24);
  v1[0] = std::byte{icmp6::type::mld_v1_report};
  v6::write_address(v1.data() + 8, mdns_group);
  const auto other = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x55);
  t.peer.send(mld_frame(mdns_group, v1, 1, true, other));
  advance(t.n, seconds(11));
  std::size_t ours = 0, sn = 0;
  for (std::size_t i = from; i < t.peer.captured.size(); ++i)
    if (auto s = decode(t.peer.captured[i]);
        s && s->icmp_type() == icmp6::type::mld_v1_report && s->h.source == t.ll()) {
      const auto g = v6::read_address(s->upper.data() + 8);
      ours += g == mdns_group ? 1 : 0;
      sn += g == io::ipv6_address::solicited_node(t.ll()) ? 1 : 0;
    }
  CHECK_EQ(ours, 0u);
  CHECK_EQ(sn, 1u); // the others are still answered
  CHECK_EQ(t.h.net.ipv6_stats()->bad_icmp, 0u);
}

TEST_CASE("netstack-ipv6: a router's redirects go with it (RFC 4861 6.3.5, 7.2.5)") {
  const auto better = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x77);
  const io::mac_address better_mac{{0x02, 0, 0, 0, 0, 0x77}};
  auto redirect = [&] {
    std::vector<std::byte> m(40);
    m[0] = std::byte{icmp6::type::redirect};
    v6::write_address(m.data() + 8, better);
    v6::write_address(m.data() + 24, remote);
    std::byte tlla[8];
    nd::write_link_layer_option(tlla, nd::option::target_link_layer, better_mac);
    m.insert(m.end(), tlla, tlla + 8);
    return m;
  };
  auto reply_macs = [](lab& t, std::size_t from) {
    std::vector<io::mac_address> r;
    for (std::size_t i = from; i < t.peer.captured.size(); ++i)
      if (auto s = decode(t.peer.captured[i]); s && s->icmp_type() == icmp6::type::echo_reply)
        r.push_back(s->dst_mac);
    return r;
  };
  for (const bool by_lifetime : {true, false}) {
    lab t;
    REQUIRE(t.link_local_up());
    t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                            io::ipv6_address::all_nodes(), ra_msg({prefix_opt{}})));
    REQUIRE(t.n.run_until([&] { return preferred(t.h, false); }, seconds(3)));
    const auto g = find_address(t.h, false)->address;
    t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), redirect()));
    advance(t.n, milliseconds(10));
    REQUIRE(t.h.net.ipv6_stats()->redirects == 1u);
    std::size_t from = t.peer.captured.size();
    t.peer.send(icmp6_frame(t.mac(), remote, g, echo_msg(1, 1), 60));
    advance(t.n, milliseconds(10));
    REQUIRE(reply_macs(t, from).size() == 1u);
    REQUIRE(reply_macs(t, from)[0] == better_mac);
    if (by_lifetime) {
      // The router leaves: nothing goes to the target it named.
      t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                              io::ipv6_address::all_nodes(), ra_msg({}, 0)));
      advance(t.n, milliseconds(10));
      from = t.peer.captured.size();
      t.peer.send(icmp6_frame(t.mac(), remote, g, echo_msg(1, 2), 60));
      advance(t.n, seconds(1));
      CHECK(reply_macs(t, from).empty());
      CHECK_EQ(t.h.net.ipv6_stats()->no_route, 1u);
    } else {
      // The target never answers its probes: NUD drops it, and the router is used again.
      advance(t.n, seconds(10));
      from = t.peer.captured.size();
      t.peer.send(icmp6_frame(t.mac(), remote, g, echo_msg(1, 2), 60));
      advance(t.n, milliseconds(10));
      const auto r = reply_macs(t, from);
      REQUIRE(r.size() == 1u);
      CHECK(r[0] == peer_mac);
    }
  }
}

namespace {
constexpr net::stack_limits wide_limits = [] {
  net::stack_limits l = v6_limits;
  l.ipv6_addresses = 8;
  l.ipv6_routers = 3;
  l.ipv6_prefixes = 6;
  return l;
}();
using wide_network = net::testing::basic_sim_network<256, wide_limits>;
} // namespace

TEST_CASE("netstack-ipv6: routers and on-link prefixes are counted by stack_limits; every "
          "prefix of an advertisement is taken") {
  basic_lab<wide_network> t;
  REQUIRE(t.link_local_up());
  for (std::uint16_t i = 1; i <= 3; ++i) {
    t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), router_ip(i),
                            io::ipv6_address::all_nodes(), ra_bare(1800)));
    advance(t.n, milliseconds(1));
  }
  std::size_t routers = 0;
  for (const auto& r : t.h.net.ipv6_routers())
    routers += r.ip.is_any() ? 0 : 1;
  CHECK_EQ(routers, 3u);
  std::vector<prefix_opt> ps;
  for (std::uint16_t i = 0; i < 6; ++i) {
    prefix_opt p;
    p.prefix = io::ipv6_address::from_groups(0x2001, 0xdb8, 0x10 + i, 0, 0, 0, 0, 0);
    ps.push_back(p);
  }
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), ra_msg(ps)));
  advance(t.n, seconds(3));
  std::size_t global = 0;
  for (const auto& a : t.h.net.ipv6_addresses())
    global += a.state == net::v6::address_state::preferred && !a.address.is_link_local();
  CHECK_EQ(global, 6u);
  for (std::uint16_t i = 0; i < 6; ++i)
    CHECK(t.h.net.ipv6_on_link(
        io::ipv6_address::from_groups(0x2001, 0xdb8, 0x10 + i, 0, 0, 0, 0, 9)));
}

TEST_CASE("netstack-ipv6: an autonomous multicast prefix forms no address") {
  lab t;
  REQUIRE(t.link_local_up());
  prefix_opt p;
  p.prefix = io::ipv6_address::from_groups(0xff00, 0, 0, 0, 0, 0, 0, 0);
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), ra_msg({p})));
  advance(t.n, seconds(3));
  CHECK(find_address(t.h, false) == nullptr);
  CHECK_EQ(t.h.net.ipv6_stats()->prefixes_ignored, 1u);
}

TEST_CASE("netstack-ipv6: a SYN to a group the host joined makes no connection "
          "(RFC 9293 MUST-57)") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  auto l = t.h.net.tcp6_listen(80);
  REQUIRE(l.has_value());
  REQUIRE(t.h.net.join_group6(mdns_group));
  const std::size_t from = t.peer.captured.size();
  tcp::segment s = syn6(41003);
  std::vector<std::byte> seg(tcp::header_length(s));
  tcp::write(seg, s, {}, {}, true);
  store_be16(seg.data() + 16, 0);
  store_be16(seg.data() + 16, ip::checksum_fold(ip::checksum_add(
                                  v6::pseudo_header_sum(peer_ll, mdns_group, v6::next::tcp,
                                                        static_cast<std::uint32_t>(seg.size())),
                                  seg)));
  t.peer.send(ipv6_frame(mcast_mac(mdns_group), peer_ll, mdns_group, v6::next::tcp, seg, 64));
  advance(t.n, milliseconds(1));
  CHECK(packets(t.peer, v6::next::tcp, from).empty());
}

TEST_CASE("netstack-ipv6: an ICMPv6 error quoting a packet to a group is ignored "
          "(RFC 4443 2.4 (d), RFC 5927)") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  auto sock = t.h.net.udp6_bind(5000);
  REQUIRE(sock.has_value());
  // What looks like our datagram from port 5000 to ff05::500.
  const auto g = app_group(0);
  const auto u = udp6_msg(t.ll(), g, 5000, 4000, 1300);
  std::vector<std::byte> quoted(v6::header_size + u.size());
  v6::header h;
  h.payload_length = static_cast<std::uint16_t>(u.size());
  h.next_header = v6::next::udp;
  h.hop_limit = 64;
  h.source = t.ll();
  h.destination = g;
  v6::write(quoted, h);
  std::memcpy(quoted.data() + v6::header_size, u.data(), u.size());
  const auto before = t.h.net.ipv6_stats()->errors_ignored;
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(),
                          error_msg(icmp6::type::packet_too_big, 0, 1280, quoted), 64));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->errors_ignored, before + 1);
  CHECK_EQ(t.h.net.ipv6_path_mtu(g), 1500);
  sock->close();
  advance(t.n, milliseconds(1));
}

TEST_CASE("netstack-ipv6: an advertisement's MTU outside 1280 to the link's MTU is ignored; "
          "one inside is taken (RFC 4861 6.3.4)") {
  lab t;
  REQUIRE(t.link_local_up());
  REQUIRE(t.h.net.ipv6_link_mtu() == 1500);
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), ra_msg({}, 1800, 64, 1279)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_link_mtu(), 1500);
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), ra_msg({}, 1800, 64, 1501)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_link_mtu(), 1500);
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), ra_msg({}, 1800, 64, 1280)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_link_mtu(), 1280);
}

TEST_CASE("netstack-ipv6: a router advertisement marks its sender a router (RFC 4861 6.3.4)") {
  lab t;
  REQUIRE(t.link_local_up());
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_nodes()), peer_ll,
                          io::ipv6_address::all_nodes(), ra_msg({}, 1800)));
  advance(t.n, milliseconds(1));
  bool router = false;
  for (const auto& n : t.h.net.ipv6_neighbors())
    router = router || (n.ip == peer_ll && n.router);
  CHECK(router);
}

TEST_CASE("netstack-ipv6: the reports sent during DAD come from the unspecified address; once "
          "the link-local address is usable every group is reported again from it "
          "(RFC 3810 5.2.13)") {
  lab t;
  REQUIRE(t.link_local_up());
  advance(t.n, seconds(3));
  const auto sn = io::ipv6_address::solicited_node(t.ll());
  std::size_t during = 0, after = 0;
  for (const auto& f : t.peer.captured)
    if (auto s = decode(f); s && s->icmp_type() == icmp6::type::mld_v2_report)
      for (std::size_t at = 8; at + mld::record_size <= s->upper.size(); at += mld::record_size)
        if (v6::read_address(s->upper.data() + at + 4) == sn) {
          during += s->h.source.is_any() ? 1 : 0;
          after += s->h.source == t.ll() ? 1 : 0;
        }
  CHECK(during >= 1u);
  CHECK(after >= 1u);
}

namespace {
task<void> trickle(net::stack& st, buffer_pool& pool, network& n, int count) {
  auto l = st.tcp6_listen(7300);
  VTR_ASSERT(l.has_value());
  auto s = co_await l->accept();
  VTR_ASSERT(s.has_value());
  for (int i = 0; i < count; ++i) {
    auto b = pool.try_acquire();
    VTR_ASSERT(!b.empty());
    std::memset(b.append(100).data(), 't', 100);
    if (!(co_await io::write_all(*s, std::move(b))).status)
      co_return;
    co_await n.ex.sleep_for(seconds(1));
  }
  s->close();
}
task<void> drain(net::stack& st, io::ipv6_endpoint to, buffer_pool& pool, std::size_t* got) {
  auto s = co_await st.tcp6_connect(to);
  VTR_ASSERT(s.has_value());
  for (;;) {
    auto c = co_await s->read(pool.try_acquire());
    if (!c.status || *c.status == 0)
      break;
    *got += *c.status;
  }
  s->close();
}
} // namespace

TEST_CASE("netstack-ipv6: TCP's forward progress confirms its peer's reachability: no probes "
          "while data is acknowledged (RFC 4861 7.3.1)") {
  fixed_buffer_pool<2048, 32> wp, rp;
  network n(41);
  auto& a = n.add_host(1);
  auto& b = n.add_host(2);
  raw_peer peer(n.seg);
  n.ex.spawn(capture(peer));
  REQUIRE(n.run_until(
      [&] { return !a.net.ipv6_link_local().is_any() && !b.net.ipv6_link_local().is_any(); },
      seconds(10)));
  std::size_t got = 0;
  REQUIRE(n.run(
      both(trickle(a.net, wp, n, 120), drain(b.net, {a.net.ipv6_link_local(), 7300}, rp, &got))));
  CHECK_EQ(got, 12'000u);
  std::size_t probes = 0;
  for (const auto& s : peer.icmp(icmp6::type::neighbor_solicitation))
    probes += s.h.source == a.net.ipv6_link_local() && s.h.destination == b.net.ipv6_link_local();
  CHECK_EQ(probes, 0u);
  peer.stop.request_cancel();
  advance(n, milliseconds(1));
}
