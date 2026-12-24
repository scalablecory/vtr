// tcp_test: RFC 9293 MUSTs (urgent, SYN retries, ACK rules, simultaneous open); RFC 9293
// Appendix B rows. The scaffolding and the list of files are in tcp_test.hpp.
#include "tcp_test.hpp"

// --- RFC 9293 MUSTs: urgent, SYN retries, ACK rules, simultaneous open -------------------

TEST_CASE("tcp: URG is processed with a zero window (RFC 9293 MUST-66)") {
  harness h(8192, 1000); // side 1 can hold 1000 bytes
  h.connect();
  const auto data = pattern(1000, 5);
  h.c[0].write(data);
  REQUIRE(
      h.run_until([&] { return h.c[0].send_window() == 0 && h.c[0].unsent_or_unacked() == 0; }));
  tcp::segment s; // the next bytes, with an urgent mark 5 bytes in, at RCV.NXT
  s.source_port = 1000;
  s.destination_port = 80;
  s.flags = tcp::flag::ack | tcp::flag::urg;
  s.sequence = tcp::seq{1000 + 1 + 1000};
  s.acknowledgment = tcp::seq{5000 + 1};
  s.urgent = 5;
  s.window = 8192;
  std::byte payload[10]{};
  s.payload = payload;
  h.c[1].on_segment(s, h.now);
  CHECK_EQ(h.c[1].readable_bytes(), 1000u); // the data is not taken...
  const auto mark = h.c[1].urgent_offset(); // ...but the mark is
  REQUIRE(mark.has_value());
  CHECK_EQ(*mark, 1005u);
}

TEST_CASE("tcp: an unanswered SYN is retried for at least 3 minutes (RFC 9293 MUST-22, MUST-23)") {
  harness h;
  h.c[0].open_active({1000}, h.now, 0);
  int syns = 0;
  while (h.c[0].current() != tcp::state::closed) {
    h.flush(0);
    syns += static_cast<int>(h.w.on_way.size());
    h.w.on_way.clear();
    h.now = h.c[0].next_deadline();
    h.c[0].on_timer(h.now);
  }
  CHECK(h.now - instant{} >= seconds(180));
  CHECK(h.now - instant{} < seconds(240));
  CHECK(h.c[0].error() == io::error::timed_out);
  CHECK_EQ(syns, 8); // the first and 7 retransmissions, on the retransmission timer
}

TEST_CASE("tcp: every second segment is acknowledged when the peer sends below our MSS") {
  // Side 0 offers MSS 1460 in its SYN but sends 1000-byte segments (its own limit, as a
  // peer behind a smaller path MTU would). Side 1's send MSS is 1460; "full-sized" for its
  // delayed ACKs is what side 0 sends.
  tcp::config c0 = test_config(), c1 = test_config();
  c1.mss = 1460;
  harness h(c0, c1, 8192, 65536, 65536);
  h.c[0].open_active({1000}, h.now, 0);
  h.flush(0);
  packet p = std::move(h.w.on_way.front());
  h.w.on_way.pop_front();
  h.now = p.at;
  auto syn = tcp::parse(p.bytes, A, B, true);
  REQUIRE(syn.has_value());
  syn->mss = 1460;
  h.c[1].open_passive(*syn, {5000}, h.now, 0);
  REQUIRE(h.run_until([&] { return h.c[0].current() == tcp::state::established; }));
  REQUIRE(h.c[1].peer_mss() == 1460);
  const auto d = pattern(200000, 14);
  std::vector<std::byte> g;
  const instant start = h.now;
  REQUIRE(transfer(h, 0, d, g));
  CHECK(g == d);
  // About one ACK per two segments, not one per delayed-ACK timer.
  CHECK(h.pure_acks[1] * 3 >= h.data_segments[0]);
  CHECK(h.now - start < seconds(2));
}

TEST_CASE("tcp: an unacceptable ACK in SYN-RECEIVED draws <SEQ=SEG.ACK><CTL=RST>") {
  harness h;
  h.c[0].open_active({1000}, h.now, 0);
  auto syn_out = h.c[0].next_output(h.now);
  REQUIRE(syn_out.has_value());
  tcp::segment syn = syn_out->seg;
  syn.source_port = 1000;
  syn.destination_port = 80;
  h.c[1].open_passive(syn, {5000}, h.now, 0);
  REQUIRE(h.c[1].current() == tcp::state::syn_received);
  auto synack = h.c[1].next_output(h.now);
  REQUIRE(synack.has_value());
  // Above SND.NXT (5001) and at SND.UNA (5000): neither acknowledges the SYN-ACK.
  for (std::uint32_t bad : {5000u + 100u, 5000u}) {
    tcp::segment ack;
    ack.flags = tcp::flag::ack;
    ack.sequence = tcp::seq{1001};
    ack.acknowledgment = tcp::seq{bad};
    ack.window = 8192;
    h.c[1].on_segment(ack, h.now);
    auto rst = h.c[1].next_output(h.now);
    REQUIRE(rst.has_value());
    CHECK(rst->seg.flags == tcp::flag::rst);
    CHECK(rst->seg.sequence == tcp::seq{bad});
    CHECK(h.c[1].current() == tcp::state::syn_received);
    CHECK(!h.c[1].next_output(h.now).has_value());
  }
  // The real ACK still completes the handshake.
  tcp::segment ack;
  ack.flags = tcp::flag::ack;
  ack.sequence = tcp::seq{1001};
  ack.acknowledgment = tcp::seq{5001};
  ack.window = 8192;
  h.c[1].on_segment(ack, h.now);
  CHECK(h.c[1].current() == tcp::state::established);
}

TEST_CASE("tcp: an unacceptable ACK in SYN-SENT draws a reset unless it carries one") {
  harness h;
  h.c[0].open_active({1000}, h.now, 0);
  REQUIRE(h.c[0].next_output(h.now).has_value()); // the SYN, ISS 1000
  tcp::segment synack;
  synack.flags = tcp::flag::syn | tcp::flag::ack;
  synack.sequence = tcp::seq{5000};
  synack.acknowledgment = tcp::seq{1000 + 50}; // beyond SND.NXT
  synack.window = 8192;
  h.c[0].on_segment(synack, h.now);
  auto rst = h.c[0].next_output(h.now);
  REQUIRE(rst.has_value());
  CHECK(rst->seg.flags == tcp::flag::rst);
  CHECK(rst->seg.sequence == tcp::seq{1050});
  CHECK(h.c[0].current() == tcp::state::syn_sent);
  // A RST with a bad ACK is dropped without an answer.
  synack.flags = tcp::flag::rst | tcp::flag::ack;
  h.c[0].on_segment(synack, h.now);
  CHECK(!h.c[0].next_output(h.now).has_value());
  CHECK(h.c[0].current() == tcp::state::syn_sent);
}

TEST_CASE("tcp: simultaneous open (RFC 9293 3.5, MUST-10)") {
  harness h;
  h.c[0].open_active({1000}, h.now, 0);
  h.c[1].open_active({5000}, h.now, 0); // both send a SYN; each sees the other's
  REQUIRE(h.run_until([&] {
    return h.c[0].current() == tcp::state::established &&
           h.c[1].current() == tcp::state::established;
  }));
  const auto data = pattern(3000, 6);
  h.c[0].write(data);
  std::vector<std::byte> got;
  REQUIRE(h.run_until([&] {
    std::byte b[1024];
    for (std::size_t n; (n = h.c[1].read(b)) > 0;)
      got.insert(got.end(), b, b + n);
    return got.size() == data.size();
  }));
  CHECK(got == data);
}

#if VTR_TCP_TIMESTAMPS
TEST_CASE("tcp: a simultaneous open with one side's SYN lacking timestamps leaves them off") {
  // Side 0 offers timestamps and side 1 does not: side 0's SYN-ACK must not carry them
  // (RFC 7323 3.2: only in reply to a SYN that had them), nor any later segment.
  for (const bool ts1 : {false, true}) {
    harness h(ts_config(), ts1 ? ts_config() : test_config());
    h.c[0].open_active({1000}, h.now, 0);
    h.c[1].open_active({5000}, h.now, 0);
    bool synack_ts = false;
    REQUIRE(h.run_until([&] {
      if ((h.last[0].flags & tcp::flag::syn) && (h.last[0].flags & tcp::flag::ack))
        synack_ts |= h.last[0].has_ts;
      return h.c[0].current() == tcp::state::established &&
             h.c[1].current() == tcp::state::established;
    }));
    CHECK(h.c[0].timestamps_on() == ts1);
    CHECK(synack_ts == ts1);
    auto d = pattern(3000, 7);
    std::vector<std::byte> g;
    REQUIRE(transfer(h, 0, d, g));
    CHECK(g == d);
    CHECK(h.last[0].has_ts == ts1);
  }
}
#endif

// --- RFC 9293 Appendix B rows without a test before phase 6c section 6 -----------------------

TEST_CASE("tcp: PSH is set only on the segment that empties the send buffer (RFC 9293 3.9.1)") {
  auto nd = test_config();
  nd.nodelay = true; // so Nagle does not hold the short tail
  harness h(nd, test_config());
  h.connect();
  const auto d = pattern(2500, 25);
  h.c[0].write(d);
  std::vector<tcp::outgoing> segs;
  while (auto o = h.c[0].next_output(h.now))
    segs.push_back(*o);
  REQUIRE(segs.size() == 3u); // 1000, 1000, 500
  CHECK(!segs[0].seg.has(tcp::flag::psh));
  CHECK(!segs[1].seg.has(tcp::flag::psh));
  CHECK(segs[2].seg.has(tcp::flag::psh));
}

TEST_CASE("tcp: our receive window's right edge never moves left (RFC 9293 3.8.6.2.2)") {
  harness h(8192, 2000); // side 1 is never read: each arrival takes from its window
  h.connect();
  std::uint32_t edge = h.last[1].acknowledgment.v + h.last[1].window;
  const auto d = pattern(300, 26);
  for (int i = 0; i < 6; ++i) {
    h.c[0].write(d);
    REQUIRE(h.run_until([&] { return h.c[0].unsent_or_unacked() == 0; }));
    const std::uint32_t now_edge = h.last[1].acknowledgment.v + h.last[1].window;
    CHECK(static_cast<std::int32_t>(now_edge - edge) >= 0);
    edge = now_edge;
  }
  CHECK_EQ(h.last[1].window, 200u); // 1800 of 2000 taken: the window shrank from the left
}

TEST_CASE("tcp: a shrunk peer window gets no new data; old data is resent (RFC 9293 3.8.6.2.1)") {
  harness h(test_config(), test_config(), 8192, 32768, 32768);
  h.connect();
  const auto d = pattern(5000, 27);
  h.c[0].write(d);
  std::vector<tcp::outgoing> segs;
  while (auto o = h.c[0].next_output(h.now))
    segs.push_back(*o);
  REQUIRE(segs.size() == 5u);
  const tcp::seq una = segs[0].seg.sequence;
  peer_ack(h, una, 2000); // the right edge moves from una + 32768 back to una + 2000
  h.c[0].write(pattern(5000, 28));
  CHECK(!h.c[0].next_output(h.now).has_value()); // nothing new beyond the shrunk window
  h.now = h.c[0].next_deadline();
  h.c[0].on_timer(h.now);
  auto rtx = h.c[0].next_output(h.now);
  REQUIRE(rtx.has_value());
  CHECK(rtx->seg.sequence == una); // retransmitted from SND.UNA, inside the window
  CHECK(h.c[0].current() == tcp::state::established);
}

TEST_CASE("tcp: window probes start after max(RTO, 500 ms), back off to 60 s (RFC 9293 3.8.6.1)") {
  harness h(8192, 2000);
  close_window(h);
  const duration first = h.c[0].next_deadline() - h.now;
  CHECK(first == std::max(h.c[0].stats().rto, milliseconds(500)));
  next_probe(h); // unanswered from here on
  const duration want[] = {seconds(1),  seconds(2),  seconds(4),  seconds(8),
                           seconds(16), seconds(32), seconds(60), seconds(60)};
  for (const duration w : want) {
    const instant before = h.now;
    next_probe(h);
    CHECK(h.now - before == w);
  }
  CHECK(!h.c[0].error().has_value()); // a closed window is not a failure (MUST-37)
}

TEST_CASE(
    "tcp: options are read from any segment, unaligned, unknown kinds skipped (RFC 9293 3.2)") {
  // A non-SYN segment: an unknown 3-byte option, then MSS at an odd offset, then NOP.
  std::byte seg[28 + 5]{};
  store_be16(seg + 0, 1000);
  store_be16(seg + 2, 80);
  seg[12] = std::byte{7 << 4}; // 28-byte header
  seg[13] = std::byte{tcp::flag::ack};
  const std::uint8_t opts[8] = {0x50, 3, 0xaa, 2, 4, 0x04, 0xd2, 1};
  std::memcpy(seg + 20, opts, sizeof opts);
  std::memcpy(seg + 28, "hello", 5);
  auto s = tcp::parse(seg, A, B, false);
  REQUIRE(s.has_value());
  CHECK_EQ(s->mss, 1234u);
  REQUIRE(s->payload.size() == 5u);
  CHECK(std::memcmp(s->payload.data(), "hello", 5) == 0);
}

TEST_CASE("tcp: SYNs carry MSS and a padded window scale; others no MSS (RFC 9293 3.7.1)") {
  harness h(tcp::config{}, tcp::config{});
  h.c[0].open_active({1000}, h.now, 0x01020304u);
  h.flush(0);
  REQUIRE(h.w.on_way.size() == 1u);
  const auto& b = h.w.on_way.front().bytes;
  // With timestamps (the default where built): NOP, NOP, TS (kind 8, length 10), TSval
  // the offset at time 0, TSecr 0. With SACK (likewise): NOP, NOP, SACK-permitted (kind
  // 4, length 2). 44 bytes with both.
  std::vector<std::uint8_t> want = {2, 4, 0x05, 0xb4, 1, 3, 3, 0}; // MSS 1460, NOP, WS 0
  if (tcp::has_timestamps)
    want.insert(want.end(), {1, 1, 8, 10, 1, 2, 3, 4, 0, 0, 0, 0});
  if (tcp::has_sack)
    want.insert(want.end(), {1, 1, 4, 2});
  const std::size_t want_size = 20 + want.size();
  REQUIRE(b.size() == want_size);
  CHECK_EQ(std::to_integer<std::size_t>(b[12]) >> 4, want_size / 4); // options end on a word
  CHECK(std::memcmp(b.data() + 20, want.data(), want.size()) == 0);
  harness g;
  g.connect();
  g.c[0].write(pattern(10, 29));
  auto o = g.c[0].next_output(g.now);
  REQUIRE(o.has_value());
  CHECK_EQ(o->seg.mss, 0u);
  CHECK_EQ(tcp::header_length(o->seg), 20u);
}

TEST_CASE("tcp: a peer that sends no MSS option is sent 536-byte segments (RFC 9293 3.7.1)") {
  harness h;
  h.c[0].open_active({1000}, h.now, 0);
  h.flush(0);
  packet p = std::move(h.w.on_way.front());
  h.w.on_way.pop_front();
  h.now = p.at;
  auto syn = tcp::parse(p.bytes, A, B, true);
  REQUIRE(syn.has_value());
  syn->mss = 0; // a SYN without the option
  h.c[1].open_passive(*syn, {5000}, h.now, 0);
  REQUIRE(h.run_until([&] { return h.c[1].current() == tcp::state::established; }));
  h.c[1].write(pattern(2000, 30));
  auto o = h.c[1].next_output(h.now);
  REQUIRE(o.has_value());
  CHECK_EQ(o->payload_length, 536u);
}

TEST_CASE("tcp: a RST carrying data is still a reset (RFC 9293 3.5.3)") {
  harness h;
  h.connect();
  std::byte junk[8]{};
  tcp::segment rst = h.last[0];
  rst.flags = tcp::flag::rst | tcp::flag::ack;
  rst.payload = std::span(junk);
  h.c[1].on_segment(rst, h.now); // at side 1's RCV.NXT
  CHECK(h.c[1].current() == tcp::state::closed);
  CHECK(h.c[1].error() == io::error::connection_reset);
  CHECK_EQ(h.c[1].readable_bytes(), 0u); // its data is not delivered
}

TEST_CASE("tcp: R2 is the application's: the connection fails after that many retransmissions") {
  auto r2 = test_config();
  r2.max_retransmissions = 3; // RFC 9293 3.8.3 MUST-21
  harness h(r2, test_config());
  h.connect();
  h.w.loss = 1.0;
  h.c[0].write(pattern(100, 31));
  REQUIRE(h.run_until([&] { return h.c[0].finished(); }));
  CHECK(h.c[0].error() == io::error::timed_out);
  CHECK_EQ(h.c[0].stats().retransmissions, 3u);
}

TEST_CASE("tcp: keep-alive is off by default, after 2 hours idle when on (RFC 9293 3.8.4)") {
  const tcp::config c{};
  CHECK(!c.keepalive);
  CHECK(c.keepalive_idle >= seconds(7200));
}

TEST_CASE("tcp: a keep-alive probe is SND.NXT - 1 with no data (RFC 9293 3.8.4)") {
  auto ka = test_config();
  ka.keepalive = true;
  ka.keepalive_idle = seconds(10);
  harness h(ka, test_config());
  h.connect();
  const tcp::seq snd_nxt = h.last[0].sequence + h.last[0].length();
  h.now = h.c[0].next_deadline();
  h.c[0].on_timer(h.now);
  auto o = h.c[0].next_output(h.now);
  REQUIRE(o.has_value());
  CHECK(o->seg.sequence == snd_nxt - 1u);
  CHECK_EQ(o->payload_length, 0u);
  CHECK_EQ(h.c[0].stats().keepalive_probes, 1u);
}
