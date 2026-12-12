// netstack_ipv6_test: ICMPv6 errors and path MTU; reassembly; the errors the host sends and
// what it does with those it receives (see ipv6_test.hpp).
#include "ipv6_test.hpp"

// --- ICMPv6 errors and path MTU ---------------------------------------------------------------

namespace {
task<void> connect6_flag(net::stack& st, io::ipv6_endpoint to, io::result<net::tcp6_stream>* out,
                         bool* done) {
  *out = co_await st.tcp6_connect(to);
  *done = true;
}
} // namespace

TEST_CASE("netstack-ipv6: Packet Too Big lowers the path MTU for UDP, clamped at 1280, never "
          "raised, aged out after ten minutes; the socket hears of it") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  fixed_buffer_pool<2048, 8> pool;
  auto sock = t.h.net.udp6_bind(5000);
  REQUIRE(sock.has_value());
  REQUIRE(t.h.net.ipv6_path_mtu(peer_ll) == 1500);
  auto r = send6(*sock, pool, {peer_ll, 4000}, 1400);
  REQUIRE(r.status.has_value());
  r.buffer.reset();
  advance(t.n, milliseconds(1));
  auto out = packets(t.peer, v6::next::udp);
  REQUIRE(out.size() == 1u);
  // An error about a packet that is not ours is ignored.
  auto forged = out[0];
  forged[8 + 15] ^= std::byte{1}; // the quoted source
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(),
                          error_msg(icmp6::type::packet_too_big, 0, 1300, forged)));
  advance(t.n, milliseconds(1));
  CHECK(t.h.net.ipv6_path_mtu(peer_ll) == 1500);
  CHECK(!sock->take_error().has_value());
  CHECK_EQ(t.h.net.ipv6_stats()->errors_ignored, 1u);
  // Ours: lowered to 1300.
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(),
                          error_msg(icmp6::type::packet_too_big, 0, 1300, out[0])));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_path_mtu(peer_ll), 1300);
  CHECK_EQ(t.h.net.ipv6_path_mtu(remote), 1500); // only for that destination
  auto e = sock->take_error();
  REQUIRE(e.has_value());
  CHECK_EQ(e->type, icmp6::type::packet_too_big);
  CHECK(e->icmp6);
  CHECK(e->destination == io::ipv6_endpoint(peer_ll, 4000));
  CHECK(e->reporter == peer_ll);
  CHECK_EQ(e->mtu, 1300);
  CHECK(!sock->take_error().has_value()); // once
  // A datagram that no longer fits is refused when the socket does not fragment; one that
  // does goes whole.
  sock->set_dont_fragment(true);
  r = send6(*sock, pool, {peer_ll, 4000}, 1300 - 48 + 1);
  CHECK(!r.status.has_value());
  CHECK(r.status.error() == io::error::message_too_long);
  r.buffer.reset();
  r = send6(*sock, pool, {peer_ll, 4000}, 1300 - 48);
  CHECK(r.status.has_value());
  r.buffer.reset();
  sock->set_dont_fragment(false);
  // Never raised by a report, never below the IPv6 minimum.
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(),
                          error_msg(icmp6::type::packet_too_big, 0, 1400, out[0])));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_path_mtu(peer_ll), 1300);
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(),
                          error_msg(icmp6::type::packet_too_big, 0, 600, out[0])));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_path_mtu(peer_ll), 1280);
  CHECK_EQ(t.h.net.ipv6_stats()->path_mtu_clamped, 1u);
  CHECK_EQ(t.h.net.ipv6_stats()->packet_too_big, 3u);
  // The estimate ages out: the link MTU again, ten minutes after it was last lowered.
  advance(t.n, seconds(590));
  CHECK_EQ(t.h.net.ipv6_path_mtu(peer_ll), 1280);
  advance(t.n, seconds(11));
  CHECK_EQ(t.h.net.ipv6_path_mtu(peer_ll), 1500);
  CHECK_EQ(t.h.net.ipv6_stats()->path_mtu_expired, 1u);
  // Port unreachable reaches the socket too.
  (void)sock->take_error();
  t.peer.send(
      icmp6_frame(t.mac(), peer_ll, t.ll(),
                  error_msg(icmp6::type::dest_unreachable, icmp6::unreachable::port, 0, out[0])));
  advance(t.n, milliseconds(1));
  e = sock->take_error();
  REQUIRE(e.has_value());
  CHECK_EQ(e->type, icmp6::type::dest_unreachable);
  CHECK_EQ(e->code, icmp6::unreachable::port);
  CHECK_EQ(e->mtu, 0);
}

TEST_CASE("netstack-ipv6: a UDP datagram over the path MTU goes in fragments") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  fixed_buffer_pool<2048, 8> pool;
  auto sock = t.h.net.udp6_bind(5000);
  REQUIRE(sock.has_value());
  constexpr std::size_t n = 2000;
  auto l = pool.try_acquire();
  auto body = l.append(n);
  for (std::size_t i = 0; i < n; ++i)
    body[i] = std::byte(i * 7);
  auto r = sock->send_to(std::move(l), {peer_ll, 4000}).await_resume();
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, n);
  r.buffer.reset();
  advance(t.n, milliseconds(1));
  auto frags = packets(t.peer, v6::next::fragment);
  REQUIRE(frags.size() == 2u);
  // Reassemble by hand: one identification, offsets in 8-byte units, M set on the first.
  std::vector<std::byte> whole(udp::header_size + n);
  std::uint32_t id = 0;
  std::size_t covered = 0;
  for (std::size_t i = 0; i < frags.size(); ++i) {
    const auto& p = frags[i];
    CHECK(p.size() <= 1500u);
    CHECK_EQ(std::to_integer<int>(p[6]), int{v6::next::fragment});
    const auto* fh = p.data() + v6::header_size;
    CHECK_EQ(std::to_integer<int>(fh[0]), int{v6::next::udp});
    const std::uint16_t word = load_be16(fh + 2);
    const std::size_t off = static_cast<std::size_t>(word >> 3) * 8;
    const bool more = (word & 1) != 0;
    CHECK(more == (i == 0));
    if (i == 0)
      id = load_be32(fh + 4);
    else
      CHECK_EQ(load_be32(fh + 4), id);
    const auto data = std::span(p).subspan(v6::header_size + v6::fragment_header_size);
    if (more)
      CHECK_EQ(data.size() % 8, 0u);
    REQUIRE(off + data.size() <= whole.size());
    std::memcpy(whole.data() + off, data.data(), data.size());
    covered += data.size();
  }
  CHECK_EQ(covered, whole.size());
  CHECK_EQ(load_be16(whole.data() + 2), 4000);
  CHECK_EQ(load_be16(whole.data() + 4), whole.size());
  CHECK_EQ(ip::checksum_fold(
               ip::checksum_add(v6::pseudo_header_sum(t.ll(), peer_ll, v6::next::udp,
                                                      static_cast<std::uint32_t>(whole.size())),
                                whole)),
           0);
  CHECK(std::to_integer<int>(whole[udp::header_size + 1999]) == ((1999 * 7) & 0xff));
  // The next datagram has another identification.
  l = pool.try_acquire();
  std::memset(l.append(n).data(), 1, n);
  r = sock->send_to(std::move(l), {peer_ll, 4000}).await_resume();
  r.buffer.reset();
  advance(t.n, milliseconds(1));
  frags = packets(t.peer, v6::next::fragment);
  REQUIRE(frags.size() == 4u);
  CHECK(load_be32(frags[2].data() + v6::header_size + 4) != id);
  CHECK_EQ(t.h.net.ipv6_stats()->datagrams_fragmented, 2u);
  CHECK_EQ(t.h.net.ipv6_stats()->fragments_sent, 4u);
}

TEST_CASE("netstack-ipv6: a Packet Too Big quoting data in flight resizes a connection's "
          "segments; one quoting no data in flight is ignored") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  fixed_buffer_pool<2048, 16> pool;
  auto l = t.h.net.tcp6_listen(90);
  REQUIRE(l.has_value());
  net::tcp6_stream keep;
  auto seg = open_unacked(t, *l, pool, 4000, &keep);
  REQUIRE(seg.size() > 1400u);
  // A sequence number far outside the window: ignored.
  auto stale = seg;
  stale[v6::header_size + 4] ^= std::byte{0x80};
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(),
                          error_msg(icmp6::type::packet_too_big, 0, 1280, stale)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_path_mtu(peer_ll), 1500);
  CHECK_EQ(t.h.net.ipv6_stats()->errors_ignored, 1u);
  const std::size_t mark = t.peer.captured.size();
  t.peer.send(
      icmp6_frame(t.mac(), peer_ll, t.ll(), error_msg(icmp6::type::packet_too_big, 0, 1280, seg)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_path_mtu(peer_ll), 1280);
  // The data in flight is sent again at once, in segments that fit.
  auto again = packets(t.peer, v6::next::tcp, mark);
  REQUIRE(!again.empty());
  std::size_t largest = 0;
  for (auto& p : again)
    largest = std::max(largest, p.size());
  CHECK(largest <= 1280u);
  CHECK(largest > 1200u);
  // A new connection to that destination starts from the estimate (its peer offering an
  // MSS for 1500 bytes).
  net::tcp6_stream keep2;
  auto seg2 = open_unacked(t, *l, pool, 4001, &keep2);
  CHECK(!seg2.empty());
  CHECK(seg2.size() <= 1280u);
  CHECK(seg2.size() > 1200u);
  keep.close();
  keep2.close();
}

TEST_CASE("netstack-ipv6: a router advertisement's smaller link MTU resizes the connections") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  fixed_buffer_pool<2048, 16> pool;
  auto l = t.h.net.tcp6_listen(90);
  REQUIRE(l.has_value());
  net::tcp6_stream keep;
  auto seg = open_unacked(t, *l, pool, 4000, &keep);
  REQUIRE(seg.size() > 1400u);
  const std::size_t mark = t.peer.captured.size();
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), ra_msg({}, 0, 0, 1280)));
  advance(t.n, milliseconds(1));
  REQUIRE(t.h.net.ipv6_link_mtu() == 1280);
  auto again = packets(t.peer, v6::next::tcp, mark);
  REQUIRE(!again.empty());
  for (auto& p : again)
    CHECK(p.size() <= 1280u);
  keep.close();
}

TEST_CASE("netstack-ipv6: port unreachable ends a connect; time exceeded does not") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  io::result<net::tcp6_stream> r = std::unexpected(io::error::closed);
  bool done = false;
  t.n.ex.spawn(connect6_flag(t.h.net, {peer_ll, 80}, &r, &done));
  advance(t.n, milliseconds(1));
  auto syns = packets(t.peer, v6::next::tcp);
  REQUIRE(syns.size() == 1u);
  t.peer.send(
      icmp6_frame(t.mac(), peer_ll, t.ll(),
                  error_msg(icmp6::type::time_exceeded, icmp6::hop_limit_exceeded, 0, syns[0])));
  advance(t.n, milliseconds(10));
  CHECK(!done); // soft: the connect goes on
  t.peer.send(
      icmp6_frame(t.mac(), peer_ll, t.ll(),
                  error_msg(icmp6::type::dest_unreachable, icmp6::unreachable::port, 0, syns[0])));
  advance(t.n, milliseconds(10));
  REQUIRE(done);
  REQUIRE(!r.has_value());
  CHECK(r.error() == io::error::connection_refused);
}

// --- reassembly -------------------------------------------------------------------------------

TEST_CASE("netstack-ipv6: fragments in any order, duplicated, are reassembled; a reply too big "
          "for the path goes in fragments") {
  fixed_buffer_pool<2048, 8> rpool;
  lab t;
  t.h.net.enable_reassembly(rpool);
  REQUIRE(t.link_local_up());
  introduce(t);
  const auto msg = echo_request(t, 1800);
  // Three fragments of 600 bytes: the last, the first, the last again, then the middle. The
  // packet's next header is the first fragment's: the others say UDP, which RFC 8200 4.5
  // ignores.
  const auto m = std::span(msg);
  t.peer.send(frag_frame(t, v6::next::udp, 1200, false, 0x1234, m.subspan(1200)));
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 0x1234, m.first(600)));
  t.peer.send(frag_frame(t, v6::next::udp, 1200, false, 0x1234, m.subspan(1200)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->echo_replies, 0u);
  t.peer.send(frag_frame(t, v6::next::udp, 600, true, 0x1234, m.subspan(600, 600)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->reassembled, 1u);
  CHECK_EQ(t.h.net.ipv6_stats()->fragments_received, 4u);
  REQUIRE(t.h.net.ipv6_stats()->echo_replies == 1u);
  // The reply (1808 bytes of ICMPv6) does not fit 1500: two fragments, all the data.
  auto frags = packets(t.peer, v6::next::fragment);
  REQUIRE(frags.size() == 2u);
  std::vector<std::byte> reply(msg.size());
  std::size_t covered = 0;
  for (auto& p : frags) {
    CHECK(p.size() <= 1500u);
    const auto* fh = p.data() + v6::header_size;
    CHECK_EQ(std::to_integer<int>(fh[0]), int{v6::next::icmp6});
    const std::size_t off = static_cast<std::size_t>(load_be16(fh + 2) >> 3) * 8;
    const auto d = std::span(p).subspan(v6::header_size + v6::fragment_header_size);
    REQUIRE(off + d.size() <= reply.size());
    std::memcpy(reply.data() + off, d.data(), d.size());
    covered += d.size();
  }
  CHECK_EQ(covered, reply.size());
  CHECK_EQ(std::to_integer<int>(reply[0]), int{icmp6::type::echo_reply});
  CHECK_EQ(icmp6::verify(t.ll(), peer_ll, reply), 0);
  CHECK(std::equal(reply.begin() + 4, reply.end(), msg.begin() + 4));
  // The slot is free again: nothing left to time out.
  advance(t.n, seconds(61));
  CHECK_EQ(t.h.net.ipv6_stats()->reassembly_timeouts, 0u);
}

TEST_CASE("netstack-ipv6: a UDP datagram in fragments reaches a socket") {
  fixed_buffer_pool<2048, 8> pool;
  network n(26);
  auto& a = n.add_host(1);
  auto& b = n.add_host(2); // reassembles into the pool its constructor took (RFC 8200 5)
  REQUIRE(n.run_until(
      [&] { return !a.net.ipv6_link_local().is_any() && !b.net.ipv6_link_local().is_any(); },
      seconds(10)));
  auto sa = a.net.udp6_bind(1000);
  auto sb = b.net.udp6_bind(2000);
  REQUIRE(sa.has_value());
  REQUIRE(sb.has_value());
  received6 got;
  n.ex.spawn(receive6(*sb, pool, &got));
  auto l = pool.try_acquire();
  auto body = l.append(1900);
  for (std::size_t i = 0; i < body.size(); ++i)
    body[i] = std::byte(i * 3);
  REQUIRE(sa->send_to(std::move(l), {b.net.ipv6_link_local(), 2000}).await_resume().status);
  REQUIRE(n.run_until([&] { return got.done; }, seconds(2)));
  REQUIRE(got.c.status.has_value());
  CHECK_EQ(got.c.status->size, 1900u);
  CHECK(got.c.status->source == io::ipv6_endpoint(a.net.ipv6_link_local(), 1000));
  CHECK(got.c.status->destination == b.net.ipv6_link_local());
  CHECK(std::to_integer<int>(got.c.buffer.bytes()[1899]) == ((1899 * 3) & 0xff));
  got.c.buffer.reset();
  CHECK_EQ(b.net.ipv6_stats()->reassembled, 1u);
}

TEST_CASE("netstack-ipv6: overlapping fragments discard the packet; malformed fragments draw "
          "parameter problems") {
  fixed_buffer_pool<2048, 8> rpool;
  lab t;
  t.h.net.enable_reassembly(rpool);
  REQUIRE(t.link_local_up());
  introduce(t);
  const auto msg = echo_request(t, 1200);
  const auto m = std::span(msg);
  // RFC 5722: [0, 608) then [600, 1208) overlap with other bytes: the packet is gone, and
  // its fragments still to come are dropped as they arrive (4), not started anew.
  auto shifted = std::vector<std::byte>(m.begin() + 600, m.end());
  shifted[0] ^= std::byte{0xff};
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 1, m.first(608)));
  t.peer.send(frag_frame(t, v6::next::icmp6, 600, false, 1, shifted));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->reassembly_overlaps, 1u);
  CHECK_EQ(t.h.net.ipv6_stats()->echo_replies, 0u);
  const auto dropped = t.h.net.ipv6_stats()->fragments_dropped;
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 1, m.first(608)));
  t.peer.send(frag_frame(t, v6::next::icmp6, 608, false, 1, m.subspan(608)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->reassembled, 0u);
  CHECK_EQ(t.h.net.ipv6_stats()->fragments_dropped, dropped + 2);
  // The record ends with the packet's 60 s, quietly (no time exceeded, no timeout counted);
  // the identification is then free.
  advance(t.n, seconds(61));
  CHECK_EQ(t.peer.count(icmp6::type::time_exceeded), 0u);
  CHECK_EQ(t.h.net.ipv6_stats()->reassembly_timeouts, 0u);
  introduce(t);
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 1, m.first(608)));
  t.peer.send(frag_frame(t, v6::next::icmp6, 608, false, 1, m.subspan(608)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->reassembled, 1u);
  // M set and a length that is not a multiple of 8: pointer to the payload length.
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 2, m.first(601)));
  // Past 65535 bytes: pointer to the fragment offset.
  t.peer.send(frag_frame(t, v6::next::icmp6, 65000, false, 3, m.first(600)));
  // A first fragment without the whole UDP header: incomplete chain (RFC 7112).
  t.peer.send(frag_frame(t, v6::next::udp, 0, true, 4, m.first(0)));
  advance(t.n, milliseconds(1));
  auto pp = t.peer.icmp(icmp6::type::parameter_problem);
  REQUIRE(pp.size() == 3u);
  CHECK_EQ(std::to_integer<int>(pp[0].upper[1]), int{v6::param::header_field});
  CHECK_EQ(load_be32(pp[0].upper.data() + 4), 4u);
  CHECK_EQ(std::to_integer<int>(pp[1].upper[1]), int{v6::param::header_field});
  CHECK_EQ(load_be32(pp[1].upper.data() + 4), 42u);
  CHECK_EQ(std::to_integer<int>(pp[2].upper[1]), int{v6::param::incomplete_chain});
  // A first fragment with the whole UDP header draws nothing.
  std::vector<std::byte> eight(8, std::byte{0});
  t.peer.send(frag_frame(t, v6::next::udp, 0, true, 5, eight));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.peer.count(icmp6::type::parameter_problem), 3u);
  // Neighbor discovery in fragments is ignored (RFC 6980).
  auto ns = ns_msg(t.ll(), true);
  icmp6::seal(peer_ll, t.ll(), ns);
  const auto na_before = t.peer.count(icmp6::type::neighbor_advertisement);
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 6, std::span(ns).first(16)));
  t.peer.send(frag_frame(t, v6::next::icmp6, 16, false, 6, std::span(ns).subspan(16)));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->reassembled, 2u);
  CHECK_EQ(t.peer.count(icmp6::type::neighbor_advertisement), na_before);
}

TEST_CASE("netstack-ipv6: an incomplete packet times out after 60 s with time exceeded if its "
          "first fragment came; a third packet evicts the oldest; an empty pool, no reassembly") {
  fixed_buffer_pool<2048, 8> rpool;
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  const auto msg = echo_request(t, 1200);
  const auto m = std::span(msg);
  {
    // With the reassembly pool empty, fragments are dropped.
    std::vector<vtr::lease> held;
    for (auto l = t.h.reasm.try_acquire(); !l.empty(); l = t.h.reasm.try_acquire())
      held.push_back(std::move(l));
    t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 9, m.first(600)));
    advance(t.n, milliseconds(1));
    CHECK_EQ(t.h.net.ipv6_stats()->fragments_dropped, 1u);
  }
  t.h.net.enable_reassembly(rpool);
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 10, m.first(600)));
  t.peer.send(frag_frame(t, v6::next::icmp6, 600, false, 11, m.subspan(600)));
  advance(t.n, seconds(59));
  CHECK_EQ(t.peer.count(icmp6::type::time_exceeded), 0u);
  introduce(t); // the neighbor entry has aged since: no resolution for the error
  advance(t.n, seconds(2));
  CHECK_EQ(t.h.net.ipv6_stats()->reassembly_timeouts, 2u);
  auto te = t.peer.icmp(icmp6::type::time_exceeded);
  REQUIRE(te.size() == 1u); // only for the packet whose first fragment came
  CHECK_EQ(std::to_integer<int>(te[0].upper[1]), int{icmp6::reassembly_time_exceeded});
  const auto q = std::span(te[0].upper).subspan(icmp6::header_size);
  CHECK_EQ(std::to_integer<int>(q[6]), int{v6::next::fragment});
  CHECK_EQ(load_be32(q.data() + v6::header_size + 4), 10u);
  CHECK(std::equal(m.begin(), m.begin() + 64, q.begin() + 48));
  // Two slots (the default): a third packet evicts the one that started first.
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 20, m.first(600)));
  advance(t.n, milliseconds(1));
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 21, m.first(600)));
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 22, m.first(600)));
  t.peer.send(frag_frame(t, v6::next::icmp6, 600, false, 20, m.subspan(600)));
  t.peer.send(frag_frame(t, v6::next::icmp6, 600, false, 21, m.subspan(600)));
  advance(t.n, milliseconds(1));
  // 22 evicted 20; 20's last fragment then started a packet anew, evicting 22; 21 completed.
  CHECK_EQ(t.h.net.ipv6_stats()->reassembly_evictions, 2u);
  CHECK_EQ(t.h.net.ipv6_stats()->echo_replies, 1u);
}

// --- errors the host sends, and what it does with those it receives (RFC 8200 4, RFC 4443) ----

namespace {
// An 8-byte destination options header before `next`, holding one option of `type` with
// four bytes of data (its type at offset 2 of the header).
std::vector<std::byte> dest_options(std::uint8_t next, std::uint8_t type) {
  return {std::byte{next}, std::byte{0}, std::byte{type}, std::byte{4},
          std::byte{0},    std::byte{0}, std::byte{0},    std::byte{0}};
}
std::vector<std::byte> cat(std::vector<std::byte> a, std::span<const std::byte> b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}
// The parameter problems the peer saw from index `from` on: (code, pointer, source).
struct problem {
  int code;
  std::uint32_t pointer;
  io::ipv6_address source;
};
std::vector<problem> problems(const raw_peer& p, std::size_t from = 0) {
  std::vector<problem> r;
  for (std::size_t i = from; i < p.captured.size(); ++i)
    if (auto s = decode(p.captured[i]);
        s && s->icmp_type() == icmp6::type::parameter_problem && s->upper.size() >= 8)
      r.push_back({std::to_integer<int>(s->upper[1]), load_be32(s->upper.data() + 4), s->h.source});
  return r;
}
std::size_t icmp_sent(const raw_peer& p, std::size_t from) {
  std::size_t n = 0;
  for (std::size_t i = from; i < p.captured.size(); ++i)
    if (auto s = decode(p.captured[i]); s && s->protocol == v6::next::icmp6)
      ++n;
  return n;
}
} // namespace

TEST_CASE("netstack-ipv6: an unrecognized option of action 10 draws parameter problem code 2 "
          "even to a group; action 11 to a group, or action 01, draws none (RFC 8200 4.2)") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  const auto all = io::ipv6_address::all_nodes();
  t.peer.send(ipv6_frame(mcast_mac(all), peer_ll, all, v6::next::destination,
                         dest_options(v6::next::none, 0x80)));
  advance(t.n, milliseconds(10));
  auto ps = problems(t.peer);
  REQUIRE(ps.size() == 1u);
  CHECK_EQ(ps[0].code, 2);
  CHECK_EQ(ps[0].pointer, 42u);  // the option's type byte
  CHECK(ps[0].source == t.ll()); // from a unicast address of ours (RFC 4443 2.2)
  t.peer.send(ipv6_frame(mcast_mac(all), peer_ll, all, v6::next::destination,
                         dest_options(v6::next::none, 0xc0)));
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::destination,
                         dest_options(v6::next::none, 0x40)));
  advance(t.n, milliseconds(10));
  CHECK_EQ(problems(t.peer).size(), 1u);
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::destination,
                         dest_options(v6::next::none, 0xc0)));
  advance(t.n, milliseconds(10));
  CHECK_EQ(problems(t.peer).size(), 2u); // action 11 to a unicast address is reported
}

TEST_CASE("netstack-ipv6: a refused header chain is dropped with the parameter problem the "
          "walk names, rate limited (RFC 8200 4, 4.4, RFC 4443 2.4 (f))") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  // A routing header with segments left: code 0 at its Routing Type field.
  const std::vector<std::byte> routing{std::byte{v6::next::none},
                                       std::byte{0},
                                       std::byte{4},
                                       std::byte{1},
                                       std::byte{0},
                                       std::byte{0},
                                       std::byte{0},
                                       std::byte{0}};
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::routing, routing));
  // An unrecognized next header: code 1 at the Next Header field naming it.
  const std::byte junk[8]{};
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), 253, junk));
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::destination, dest_options(253, 0x01)));
  advance(t.n, milliseconds(10));
  auto ps = problems(t.peer);
  REQUIRE(ps.size() == 3u);
  CHECK_EQ(ps[0].code, 0);
  CHECK_EQ(ps[0].pointer, 42u);
  CHECK_EQ(ps[1].code, 1);
  CHECK_EQ(ps[1].pointer, 6u);
  CHECK_EQ(ps[2].code, 1);
  CHECK_EQ(ps[2].pointer, 40u);
  // Twenty more at once: the burst (10) less the three is all that goes.
  for (int i = 0; i < 20; ++i)
    t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), 253, junk));
  advance(t.n, milliseconds(10));
  CHECK_EQ(problems(t.peer).size(), 10u);
  CHECK(t.h.net.ipv6_stats()->errors_rate_limited >= 13u);
}

TEST_CASE("netstack-ipv6: No Next Header ends the packet: what follows is ignored (RFC 8200 4.7)") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  const std::size_t mark = t.peer.captured.size();
  const std::byte junk[16]{std::byte{0xff}, std::byte{0xff}};
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::none, junk));
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::destination,
                         cat(dest_options(v6::next::none, 0x01), junk)));
  advance(t.n, milliseconds(10));
  CHECK_EQ(icmp_sent(t.peer, mark), 0u);
  CHECK_EQ(t.h.net.ipv6_stats()->unknown_next_header, 0u);
}

TEST_CASE("netstack-ipv6: an upper layer the stack does not take (ESP, AH; TCP without "
          "connection slots) draws parameter problem code 1 (RFC 8200 4)") {
  {
    lab t;
    REQUIRE(t.link_local_up());
    introduce(t);
    const std::byte esp[16]{};
    t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::esp, esp));
    t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::destination,
                           cat(dest_options(v6::next::ah, 0x01), esp)));
    advance(t.n, milliseconds(10));
    auto ps = problems(t.peer);
    REQUIRE(ps.size() == 2u);
    CHECK_EQ(ps[0].code, 1);
    CHECK_EQ(ps[0].pointer, 6u);
    CHECK_EQ(ps[1].code, 1);
    CHECK_EQ(ps[1].pointer, 40u);
    CHECK_EQ(t.h.net.ipv6_stats()->unknown_next_header, 2u);
  }
  {
    constexpr net::stack_limits no_tcp = [] {
      net::stack_limits l = v6_limits;
      l.connections = 0;
      return l;
    }();
    net::testing::basic_sim_network<256, no_tcp> n;
    auto& h = n.add_host(2);
    raw_peer peer(n.seg);
    n.ex.spawn(capture(peer));
    REQUIRE(n.run_until([&] { return !h.net.ipv6_link_local().is_any(); }, seconds(5)));
    const auto ll = h.net.ipv6_link_local();
    const auto group = io::ipv6_address::solicited_node(ll);
    peer.send(icmp6_frame(mcast_mac(group), peer_ll, group, ns_msg(ll, true)));
    advance(n, milliseconds(1));
    const std::byte segment[20]{};
    peer.send(ipv6_frame(h.port.mac(), peer_ll, ll, v6::next::tcp, segment));
    advance(n, milliseconds(10));
    auto ps = problems(peer);
    REQUIRE(ps.size() == 1u);
    CHECK_EQ(ps[0].code, 1);
    CHECK_EQ(ps[0].pointer, 6u);
    peer.stop.request_cancel();
    advance(n, milliseconds(1));
  }
}

TEST_CASE("netstack-ipv6: an error of unknown type reaches the socket it is about; an "
          "unknown informational message and a router solicitation are discarded "
          "(RFC 4443 2.4 (a), (b), RFC 4861 6.2.6)") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  fixed_buffer_pool<2048, 8> pool;
  auto sock = t.h.net.udp6_bind(5000);
  REQUIRE(sock.has_value());
  auto r = send6(*sock, pool, {peer_ll, 4000}, 100);
  REQUIRE(r.status.has_value());
  r.buffer.reset();
  advance(t.n, milliseconds(1));
  auto out = packets(t.peer, v6::next::udp);
  REQUIRE(out.size() == 1u);
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), error_msg(5, 7, 0, out[0])));
  advance(t.n, milliseconds(1));
  auto e = sock->take_error();
  REQUIRE(e.has_value());
  CHECK_EQ(e->type, 5);
  CHECK_EQ(e->code, 7);
  // Informational: type 200, and a router solicitation (a host is no router).
  const std::size_t mark = t.peer.captured.size();
  const auto before = *t.h.net.ipv6_stats();
  std::vector<std::byte> info(8);
  info[0] = std::byte{200};
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), info));
  std::vector<std::byte> rs(8);
  rs[0] = std::byte{icmp6::type::router_solicitation};
  t.peer.send(icmp6_frame(mcast_mac(io::ipv6_address::all_routers()), peer_ll,
                          io::ipv6_address::all_routers(), rs));
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), rs));
  advance(t.n, milliseconds(10));
  CHECK_EQ(icmp_sent(t.peer, mark), 0u);
  const auto after = *t.h.net.ipv6_stats();
  CHECK_EQ(after.errors_received, before.errors_received);
  CHECK_EQ(after.bad_icmp, before.bad_icmp);
  CHECK_EQ(after.errors_sent, before.errors_sent);
  // A host sends no router advertisement or redirect, whatever it heard (RFC 4861 6.2.6, 8.2).
  CHECK_EQ(t.peer.count(icmp6::type::router_advertisement), 0u);
  CHECK_EQ(t.peer.count(icmp6::type::redirect), 0u);
}

TEST_CASE("netstack-ipv6: no error answers an ICMPv6 error or redirect, behind extension "
          "headers or in a first fragment; an echo request there draws one (RFC 4443 2.4 "
          "(e.1), (e.2))") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  std::vector<std::byte> unreachable(48);
  unreachable[0] = std::byte{icmp6::type::dest_unreachable};
  std::vector<std::byte> redirect(40);
  redirect[0] = std::byte{icmp6::type::redirect};
  std::vector<std::byte> echo = echo_msg(1, 1, 40);
  // Behind a destination options header with an option of action 10.
  for (const auto* m : {&unreachable, &redirect})
    t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::destination,
                           cat(dest_options(v6::next::icmp6, 0x80), *m)));
  advance(t.n, milliseconds(10));
  CHECK(problems(t.peer).empty());
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::destination,
                         cat(dest_options(v6::next::icmp6, 0x80), echo)));
  advance(t.n, milliseconds(10));
  CHECK_EQ(problems(t.peer).size(), 1u);
  // A first fragment not a multiple of 8 bytes long (payload length refused, RFC 8200 4.5).
  unreachable.resize(44);
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 1, unreachable));
  advance(t.n, milliseconds(10));
  CHECK_EQ(problems(t.peer).size(), 1u);
  echo.resize(44);
  t.peer.send(frag_frame(t, v6::next::icmp6, 0, true, 2, echo));
  advance(t.n, milliseconds(10));
  auto ps = problems(t.peer);
  REQUIRE(ps.size() == 2u);
  CHECK_EQ(ps[1].pointer, 4u);
}

TEST_CASE("netstack-ipv6: no error answers a packet from the unspecified address or a "
          "multicast source (RFC 4443 2.4 (e.6))") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  const std::byte junk[8]{};
  t.peer.send(ipv6_frame(t.mac(), io::ipv6_address::any(), t.ll(), 253, junk));
  t.peer.send(ipv6_frame(t.mac(), io::ipv6_address::all_nodes(), t.ll(), 253, junk));
  advance(t.n, milliseconds(10));
  CHECK(problems(t.peer).empty());
  CHECK_EQ(t.h.net.ipv6_stats()->errors_sent, 0u); // not even attempted
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), 253, junk));
  advance(t.n, milliseconds(10));
  CHECK_EQ(problems(t.peer).size(), 1u); // the control: a unicast source is answered
}

TEST_CASE("netstack-ipv6: the error rate and burst are configurable; a burst of 0 sends no "
          "errors at all, Destination Unreachable included (RFC 4443 2.4 (f), 3.1)") {
  {
    lab t(1, [](net::stack_config& c) {
      c.icmp_errors_per_second = 1;
      c.icmp_error_burst = 2;
    });
    REQUIRE(t.link_local_up());
    introduce(t);
    const std::byte junk[8]{};
    for (int i = 0; i < 5; ++i)
      t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), 253, junk));
    advance(t.n, milliseconds(10));
    CHECK_EQ(problems(t.peer).size(), 2u);
    advance(t.n, milliseconds(1100)); // one token back
    for (int i = 0; i < 3; ++i)
      t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), 253, junk));
    advance(t.n, milliseconds(10));
    CHECK_EQ(problems(t.peer).size(), 3u);
  }
  {
    lab t(1, [](net::stack_config& c) { c.icmp_error_burst = 0; });
    REQUIRE(t.link_local_up());
    introduce(t);
    const std::size_t mark = t.peer.captured.size();
    std::vector<std::byte> udp(8);
    store_be16(udp.data() + 2, 4444); // no socket: port unreachable, were errors on
    store_be16(udp.data() + 4, 8);
    t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), v6::next::udp, udp));
    const std::byte junk[8]{};
    t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), 253, junk));
    advance(t.n, seconds(2));
    CHECK_EQ(t.peer.count(icmp6::type::dest_unreachable), 0u);
    CHECK(problems(t.peer, mark).empty());
    CHECK(t.h.net.ipv6_stats()->errors_rate_limited >= 1u);
  }
}

TEST_CASE("netstack-ipv6: a parameter problem about a segment is a hard error for TCP when "
          "it names an unrecognized next header, a soft one otherwise (RFC 4443 3.4)") {
  for (const std::uint8_t code : {std::uint8_t{0}, std::uint8_t{1}}) {
    lab t;
    REQUIRE(t.link_local_up());
    introduce(t);
    io::result<net::tcp6_stream> r = std::unexpected(io::error::closed);
    bool done = false;
    t.n.ex.spawn(connect6_flag(t.h.net, {peer_ll, 80}, &r, &done));
    advance(t.n, milliseconds(1));
    auto syns = packets(t.peer, v6::next::tcp);
    REQUIRE(syns.size() == 1u);
    t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(),
                            error_msg(icmp6::type::parameter_problem, code, 6, syns[0])));
    advance(t.n, milliseconds(10));
    if (code == 0) {
      CHECK(!done); // soft: the connect goes on; port unreachable then ends it
      t.peer.send(icmp6_frame(
          t.mac(), peer_ll, t.ll(),
          error_msg(icmp6::type::dest_unreachable, icmp6::unreachable::port, 0, syns[0])));
      advance(t.n, milliseconds(10));
      CHECK(done);
    } else {
      REQUIRE(done);
      REQUIRE(!r.has_value());
      CHECK(r.error() == io::error::connection_refused);
    }
  }
}

TEST_CASE("netstack-ipv6: an echo request to a group is answered from a unicast address of "
          "ours; one from the unspecified address is not answered (RFC 4443 4.2)") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  const auto all = io::ipv6_address::all_nodes();
  t.peer.send(icmp6_frame(mcast_mac(all), peer_ll, all, echo_msg(3, 1)));
  advance(t.n, milliseconds(10));
  auto replies = t.peer.icmp(icmp6::type::echo_reply);
  REQUIRE(replies.size() == 1u);
  CHECK(replies[0].h.source == t.ll());
  CHECK(replies[0].h.destination == peer_ll);
  t.peer.send(icmp6_frame(t.mac(), io::ipv6_address::any(), t.ll(), echo_msg(3, 2)));
  t.peer.send(icmp6_frame(mcast_mac(all), io::ipv6_address::any(), all, echo_msg(3, 3)));
  advance(t.n, milliseconds(10));
  CHECK_EQ(t.peer.count(icmp6::type::echo_reply), 1u);
  CHECK_EQ(t.h.net.ipv6_stats()->echo_replies, 1u); // not even attempted
}

TEST_CASE("netstack-ipv6: Packet Too Big about an echo reply, or a datagram from a closed "
          "port, lowers the estimate too (RFC 8201 4)") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), echo_msg(3, 1, 1200)));
  advance(t.n, milliseconds(1));
  auto replies = packets(t.peer, v6::next::icmp6);
  REQUIRE(!replies.empty());
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(),
                          error_msg(icmp6::type::packet_too_big, 0, 1300, replies.back())));
  t.peer.send(
      icmp6_frame(t.mac(), peer_ll, t.ll(),
                  error_msg(icmp6::type::packet_too_big, 0, 1400, ours(t, remote, v6::next::udp))));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_path_mtu(peer_ll), 1300);
  CHECK_EQ(t.h.net.ipv6_path_mtu(remote), 1400);
  CHECK_EQ(t.h.net.ipv6_stats()->errors_ignored, 0u);
  // Other errors about them change nothing.
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(),
                          error_msg(icmp6::type::dest_unreachable, 0, 0, replies.back())));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_stats()->errors_ignored, 1u);
}

TEST_CASE("netstack-ipv6: the destination table holds eight estimates; a ninth evicts the "
          "oldest, whose destination goes back to the link MTU (RFC 8201 5.2)") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  std::vector<io::ipv6_address> dsts;
  for (std::uint16_t i = 1; i <= 9; ++i)
    dsts.push_back(io::ipv6_address::from_groups(0x2001, 0xdb8, 7, 0, 0, 0, 0, i));
  for (std::size_t i = 0; i < 8; ++i) {
    t.peer.send(icmp6_frame(
        t.mac(), peer_ll, t.ll(),
        error_msg(icmp6::type::packet_too_big, 0, 1300, ours(t, dsts[i], v6::next::icmp6))));
    advance(t.n, milliseconds(10)); // each lowered later than the one before
  }
  for (std::size_t i = 0; i < 8; ++i)
    CHECK_EQ(t.h.net.ipv6_path_mtu(dsts[i]), 1300);
  t.peer.send(icmp6_frame(
      t.mac(), peer_ll, t.ll(),
      error_msg(icmp6::type::packet_too_big, 0, 1300, ours(t, dsts[8], v6::next::icmp6))));
  advance(t.n, milliseconds(1));
  CHECK_EQ(t.h.net.ipv6_path_mtu(dsts[8]), 1300);
  CHECK_EQ(t.h.net.ipv6_path_mtu(dsts[0]), 1500); // the oldest went
  for (std::size_t i = 1; i < 8; ++i)
    CHECK_EQ(t.h.net.ipv6_path_mtu(dsts[i]), 1300);
}

TEST_CASE("netstack-ipv6: every packet the host sends but TCP's has traffic class 0 "
          "(RFC 8200 7)") {
  lab t;
  REQUIRE(t.link_local_up());
  introduce(t);
  fixed_buffer_pool<2048, 8> pool;
  auto sock = t.h.net.udp6_bind(5000);
  REQUIRE(sock.has_value());
  auto r = send6(*sock, pool, {peer_ll, 4000}, 100);
  r.buffer.reset();
  t.peer.send(icmp6_frame(t.mac(), peer_ll, t.ll(), echo_msg(3, 1)));
  const std::byte junk[8]{};
  t.peer.send(ipv6_frame(t.mac(), peer_ll, t.ll(), 253, junk));
  REQUIRE(t.h.net.join_group6(io::ipv6_address::from_groups(0xff02, 0, 0, 0, 0, 0, 0, 0xfb)));
  advance(t.n, seconds(3));
  std::size_t seen = 0;
  for (auto& f : t.peer.captured)
    if (auto s = decode(f); s && s->protocol != v6::next::tcp) {
      ++seen;
      CHECK_EQ(s->h.traffic_class, 0);
      // Flows (UDP, the echo reply) carry their label; the rest, which is no flow, 0.
      const bool flow = s->protocol == v6::next::udp ||
                        (s->protocol == v6::next::icmp6 &&
                         std::to_integer<std::uint8_t>(s->upper[0]) == icmp6::type::echo_reply);
      CHECK_EQ(s->h.flow_label != 0u, flow);
    }
  CHECK(seen >= 8u); // MLD reports, DAD, router solicitations, UDP, echo reply, the error
}
