// tcp_test: Nagle, delayed and out-of-order ACKs; urgent data, keep-alive and the MSS
// floor; the retransmission timer; blind injection. The scaffolding and the list of files
// are in tcp_test.hpp.
#include "tcp_test.hpp"

// --- Nagle, delayed and out-of-order ACKs ------------------------------------------------

namespace {
// Writes `n` one-byte messages back to back, flushing after each, before anything arrives.
std::uint64_t tinygrams(harness& h, int n) {
  const std::uint64_t before = h.data_segments[0];
  const std::byte b{1};
  for (int i = 0; i < n; ++i) {
    h.c[0].write(std::span(&b, 1));
    h.flush(0);
  }
  return h.data_segments[0] - before;
}
} // namespace

TEST_CASE("tcp: Nagle holds small segments while data is unacknowledged; nodelay does not") {
  {
    harness h;
    h.connect();
    CHECK_EQ(tinygrams(h, 10), 1u); // the first goes, the rest wait for its ACK
    CHECK(h.c[0].stats().nagle_holds > 0u);
    REQUIRE(h.run_until([&] { return h.c[1].readable_bytes() == 10; }));
    CHECK_EQ(h.data_segments[0], 2u); // everything held went in one segment
  }
  {
    auto nd = test_config();
    nd.nodelay = true;
    harness h(nd, test_config());
    h.connect();
    CHECK_EQ(tinygrams(h, 10), 10u);
  }
  {
    harness h;
    h.connect();
    h.c[0].set_nodelay(true); // per connection, after the handshake
    CHECK_EQ(tinygrams(h, 5), 5u);
  }
}

TEST_CASE("tcp: a push sends data Nagle holds, once, then Nagle holds again") {
  harness h;
  h.connect();
  CHECK_EQ(tinygrams(h, 3), 1u); // the first goes; two bytes are held
  h.c[0].push();
  h.flush(0);
  CHECK_EQ(h.data_segments[0], 2u); // the held bytes went at once, before any ACK
  CHECK_EQ(tinygrams(h, 3), 0u);    // the push is spent: new small writes wait again
  h.c[0].push();
  h.c[0].push(); // a second push with the same data held is the same push
  h.flush(0);
  CHECK_EQ(h.data_segments[0], 3u);
  h.c[0].push(); // nothing held: the next small write is not pushed
  CHECK_EQ(tinygrams(h, 1), 0u);
}

TEST_CASE("tcp: ACKs are delayed for one small segment, immediate for two full ones") {
  {
    harness h;
    h.connect();
    const instant start = h.now;
    auto d = pattern(10, 10);
    h.c[0].write(d);
    REQUIRE(h.run_until([&] { return h.c[0].unsent_or_unacked() == 0; }));
    CHECK(h.now - start >= milliseconds(40)); // the default delay, plus two 5 ms hops
    CHECK(h.now - start <= milliseconds(50));
    CHECK_EQ(h.c[1].stats().delayed_acks, 1u);
  }
  {
    harness h;
    h.connect();
    const instant start = h.now;
    auto d = pattern(2000, 11); // two full-sized segments
    h.c[0].write(d);
    REQUIRE(h.run_until([&] { return h.c[0].unsent_or_unacked() == 0; }));
    CHECK(h.now - start < milliseconds(50));
  }
  {
    auto q = test_config();
    q.quickack = true;
    harness h(test_config(), q);
    h.connect();
    const instant start = h.now;
    auto d = pattern(10, 12);
    h.c[0].write(d);
    REQUIRE(h.run_until([&] { return h.c[0].unsent_or_unacked() == 0; }));
    CHECK(h.now - start < milliseconds(50));
    CHECK_EQ(h.c[1].stats().delayed_acks, 0u);
  }
}

TEST_CASE("tcp: an out-of-order segment is acknowledged at once") {
  auto nd = test_config();
  nd.nodelay = true; // so the small tail is not held behind the lost segment
  harness h(nd, test_config());
  h.connect();
  h.w.drop_nth = 1;
  auto d = pattern(1500, 13); // a full segment (lost) and a small one
  h.c[0].write(d);
  h.flush(0);
  const std::uint64_t acks = h.pure_acks[1];
  REQUIRE(h.run_until([&] { return h.c[1].stats().out_of_order > 0; }));
  h.flush(1);
  CHECK_EQ(h.pure_acks[1], acks + 1); // the duplicate ACK went immediately
}

TEST_CASE("tcp: out-of-order ranges nearest the hole are kept when the range set is full") {
  // Reordering left four ranges far ahead; the data that arrived next, just past the
  // hole, was written but not tracked, so filling the hole acknowledged one segment at a
  // time: without SACK the peer was left to its retransmission timer for each (an upload
  // under netem 'delay 20ms 5ms' stalled for minutes). Without SACK: with it, no reported
  // range gives way ("the receiver never forgets a SACKed range").
  tcp::config cfg = test_config();
#if VTR_TCP_SACK
  cfg.sack = false;
#endif
  harness h(cfg, cfg);
  h.connect();
  std::byte one[1]{};
  h.c[0].write(std::span(one));
  auto out = h.c[0].next_output(h.now);
  REQUIRE(out.has_value());
  const tcp::segment tmpl = out->seg; // its sequence is the receiver's next expected
  constexpr std::uint32_t seg = 100;
  const auto d = pattern(12 * seg, 15);
  auto deliver = [&](std::uint32_t k) {
    tcp::segment s = tmpl;
    s.sequence = tmpl.sequence + k * seg;
    s.payload = std::span(d).subspan(k * seg, seg);
    h.c[1].on_segment(s, h.now);
  };
  for (std::uint32_t k : {10u, 8u, 6u, 4u}) // fills the range set, far from the hole
    deliver(k);
  for (std::uint32_t k : {2u, 1u, 3u}) // nearer: 1 to 3 join each other and then 4
    deliver(k);
  CHECK_EQ(h.c[1].readable_bytes(), 0u);
  deliver(0); // the hole
  CHECK_EQ(h.c[1].readable_bytes(), std::size_t{5 * seg});
  REQUIRE(h.c[1].readable_bytes() == 5 * seg);
  std::vector<std::byte> got(5 * seg);
  CHECK_EQ(h.c[1].read(got), got.size());
  CHECK(std::equal(got.begin(), got.end(), d.begin()));
  CHECK_EQ(h.c[1].stats().ranges_dropped, 1u); // the farthest, [10], gave way to [2]
  // The evicted far range comes again (retransmitted) and is taken as usual.
  for (std::uint32_t k : {5u, 6u, 7u, 8u, 9u, 10u, 11u})
    deliver(k);
  CHECK_EQ(h.c[1].readable_bytes(), std::size_t{7 * seg});
  std::vector<std::byte> rest(7 * seg);
  CHECK_EQ(h.c[1].read(rest), rest.size());
  CHECK(std::equal(rest.begin(), rest.end(), d.begin() + 5 * seg));
}

TEST_CASE("tcp: a segment that fills a hole is acknowledged at once (RFC 5681 4.2)") {
  harness h;
  h.connect();
  std::byte one[1]{};
  h.c[0].write(std::span(one));
  auto out = h.c[0].next_output(h.now);
  REQUIRE(out.has_value());
  const tcp::segment tmpl = out->seg;
  constexpr std::uint32_t seg = 100;
  const auto d = pattern(3 * seg, 16);
  auto deliver = [&](std::uint32_t k) {
    tcp::segment s = tmpl;
    s.sequence = tmpl.sequence + k * seg;
    s.payload = std::span(d).subspan(k * seg, seg);
    h.c[1].on_segment(s, h.now);
  };
  deliver(1); // out of order: a duplicate ACK at once
  auto dup = h.c[1].next_output(h.now);
  REQUIRE(dup.has_value());
  CHECK(dup->seg.acknowledgment == tmpl.sequence);
  deliver(0); // fills the hole: acknowledged at once, not after the delayed-ACK timer
  auto fill = h.c[1].next_output(h.now);
  REQUIRE(fill.has_value());
  CHECK(fill->seg.acknowledgment == tmpl.sequence + 2 * seg);
  deliver(2); // one small segment in order: this one waits for the delayed-ACK timer
  CHECK(!h.c[1].next_output(h.now).has_value());
}

TEST_CASE("tcp: challenge ACKs share a per-second budget") {
  tcp::challenge_limiter lim;
  lim.per_window = 2;
  harness h(test_config(), test_config(), 8192, 8192, 8192, &lim);
  h.connect();
  std::byte buf[16]{};
  h.c[0].write(std::span(buf, 10));
  auto out = h.c[0].next_output(h.now);
  REQUIRE(out.has_value());
  tcp::segment bad = out->seg;
  bad.flags = tcp::flag::rst;
  bad.sequence = bad.sequence + 5;
  bad.payload = {};
  for (int i = 0; i < 5; ++i)
    h.c[1].on_segment(bad, h.now);
  CHECK_EQ(h.c[1].stats().challenge_acks, 2u);
  CHECK_EQ(h.c[1].stats().challenge_acks_suppressed, 3u);
  CHECK_EQ(lim.suppressed, 3u);
  h.now = h.now + seconds(1);
  h.c[1].on_segment(bad, h.now);
  CHECK_EQ(h.c[1].stats().challenge_acks, 3u);
  CHECK(h.c[1].current() == tcp::state::established);
  // An ACK for data never sent is dropped with a challenge, not processed.
  tcp::segment future = out->seg;
  future.acknowledgment = future.acknowledgment + 100000;
  future.payload = {};
  h.c[1].on_segment(future, h.now);
  CHECK_EQ(h.c[1].stats().challenge_acks, 4u);
}

// --- urgent data, keep-alive and the MSS floor -------------------------------------------

TEST_CASE("tcp: urgent data is delivered inline and its mark reported") {
  harness h;
  h.connect();
  auto d = pattern(15, 14);
  h.c[0].write(std::span(d).first(10));
  h.c[0].mark_urgent();
  h.c[0].write(std::span(d).subspan(10));
  REQUIRE(h.run_until([&] { return h.c[1].readable_bytes() == 15; }));
  CHECK_EQ(h.c[1].stats().urgent_marks, 1u);
  REQUIRE(h.c[1].urgent_offset().has_value());
  CHECK_EQ(h.c[1].urgent_offset().value_or(0), 10u);
  std::byte buf[16];
  CHECK_EQ(h.c[1].read(std::span(buf, 4)), 4u);
  CHECK_EQ(h.c[1].urgent_offset().value_or(0), 6u);
  CHECK_EQ(h.c[1].read(std::span(buf, 11)), 11u);
  CHECK(!h.c[1].urgent_offset().has_value());
  CHECK(std::memcmp(buf, d.data() + 4, 11) == 0);
}

TEST_CASE("tcp: keep-alive probes an idle connection and aborts a dead one") {
  auto ka = test_config();
  ka.keepalive = true;
  ka.keepalive_idle = seconds(10);
  ka.keepalive_interval = seconds(1);
  ka.keepalive_probes = 3;
  harness h(ka, test_config());
  h.connect();
  const instant start = h.now;
  REQUIRE(h.run_until([&] { return h.now >= start + seconds(25); }));
  CHECK(h.c[0].stats().keepalive_probes >= 2u); // each answered, so the idle timer restarts
  CHECK(!h.c[0].error().has_value());
  h.w.loss = 1.0;
  const instant cut = h.now;
  REQUIRE(h.run_until([&] { return h.c[0].finished(); }));
  CHECK(h.c[0].error() == io::error::timed_out);
  CHECK(h.now - cut <= seconds(10 + 4));
  // Off by default: an idle connection without it sends nothing.
  harness quiet;
  quiet.connect();
  const std::uint64_t acks = quiet.pure_acks[0];
  quiet.now = quiet.now + seconds(100000);
  quiet.c[0].on_timer(quiet.now);
  quiet.flush(0);
  CHECK_EQ(quiet.pure_acks[0], acks);
}

TEST_CASE("tcp: a tiny peer MSS is raised to min_mss (no one-byte segments)") {
  auto tiny = test_config();
  tiny.mss = 8; // the peer advertises 8
  harness h(test_config(), tiny);
  h.connect();
  auto d = pattern(640, 3);
  CHECK_EQ(h.c[0].write(d), 640u);
  REQUIRE(h.run_until([&] { return h.c[1].readable_bytes() == 640; }));
  CHECK(h.data_segments[0] <= 10u); // 64-byte segments, not 80 of 8
  // A larger min_mss never exceeds what we would send anyway.
  auto big_min = test_config();
  big_min.min_mss = 4000;
  harness g(big_min, test_config());
  g.connect();
  auto e = pattern(3000, 4);
  CHECK_EQ(g.c[0].write(e), 3000u);
  REQUIRE(g.run_until([&] { return g.c[1].readable_bytes() == 3000; }));
  CHECK(g.data_segments[0] >= 3u); // still at most 1460 per segment
}

// --- the retransmission timer (RFC 6298) -------------------------------------------------

TEST_CASE("tcp: after a SYN or SYN-ACK timeout the RTO starts data at 3 s (RFC 6298 5.7)") {
  {
    harness h; // the first SYN is lost
    h.c[0].open_active({1000}, h.now, 0);
    h.flush(0);
    h.w.on_way.clear();
    h.now = h.c[0].next_deadline(); // 1 s: the SYN is retransmitted
    h.c[0].on_timer(h.now);
    h.flush(0);
    REQUIRE(h.w.on_way.size() == 1u);
    packet p = std::move(h.w.on_way.front());
    h.w.on_way.pop_front();
    h.now = p.at;
    auto syn = tcp::parse(p.bytes, A, B, true);
    REQUIRE(syn.has_value());
    h.c[1].open_passive(*syn, {5000}, h.now, 0);
    REQUIRE(h.run_until([&] { return h.c[0].current() == tcp::state::established; }));
    CHECK(h.c[0].stats().rto == seconds(3)); // not the backed-off 2 s, and no RTT sample
  }
  {
    harness h; // the first SYN-ACK is lost
    h.c[0].open_active({1000}, h.now, 0);
    h.flush(0);
    packet p = std::move(h.w.on_way.front());
    h.w.on_way.pop_front();
    h.now = p.at;
    auto syn = tcp::parse(p.bytes, A, B, true);
    REQUIRE(syn.has_value());
    h.c[1].open_passive(*syn, {5000}, h.now, 0);
    h.flush(1);
    h.w.on_way.clear();
    REQUIRE(h.run_until([&] {
      return h.c[0].current() == tcp::state::established &&
             h.c[1].current() == tcp::state::established;
    }));
    CHECK(h.c[1].stats().rto == seconds(3));
  }
  {
    harness h; // no timeout: the RTO comes from the handshake's RTT sample
    h.connect();
    CHECK(h.c[0].stats().rto < seconds(3));
  }
}

TEST_CASE("tcp: RTO from RTT samples, backoff and Karn's rule (RFC 6298)") {
  tcp::config cfg = test_config();
  cfg.rto_min = milliseconds(1); // expose the formula
  cfg.quickack = true;           // no delayed ACK inflating the samples
  harness h(cfg, cfg);
  h.connect(); // the handshake's sample: 10 ms round trip
  CHECK(h.c[0].stats().srtt == milliseconds(10));
  CHECK(h.c[0].stats().rto == milliseconds(30)); // SRTT + 4 * RTTVAR (R/2)
  // The first data segment is lost: the timer doubles the RTO (5.5)...
  h.w.drop_nth = 1;
  const auto data = pattern(100, 1);
  h.c[0].write(data);
  REQUIRE(h.run_until([&] { return h.c[0].stats().timeouts == 1; }));
  CHECK(h.c[0].stats().rto == milliseconds(60));
  // ...and the ACK of the retransmission gives no sample (Karn, 3): the RTO stays.
  REQUIRE(h.run_until([&] { return h.c[0].unsent_or_unacked() == 0; }));
  CHECK(h.c[0].stats().rto == milliseconds(60));
  // A segment sent once is timed again.
  h.c[0].write(data);
  REQUIRE(h.run_until([&] { return h.c[0].unsent_or_unacked() == 0; }));
  CHECK(h.c[0].stats().rto < milliseconds(60));
}

TEST_CASE("tcp: a later RTT sample updates RTTVAR, then SRTT, with 1/4 and 1/8 (RFC 6298 2.3)") {
  tcp::config cfg = test_config();
  cfg.rto_min = milliseconds(1);
  cfg.quickack = true;
  harness h(cfg, cfg);
  h.connect(); // SRTT 10 ms, RTTVAR 5 ms
  h.w.latency = milliseconds(10);
  const auto data = pattern(100, 2);
  h.c[0].write(data);
  REQUIRE(h.run_until([&] { return h.c[0].unsent_or_unacked() == 0; }));
  // R' = 20 ms: RTTVAR = 3/4 5 + 1/4 |10 - 20| = 6.25; SRTT = 7/8 10 + 1/8 20 = 11.25;
  // RTO = 11.25 + 4 * 6.25 = 36.25 ms. SRTT updated first would give RTO 35 ms.
  CHECK(h.c[0].stats().srtt == microseconds(11250));
  CHECK(h.c[0].stats().rto == microseconds(36250));
}

TEST_CASE("tcp: a K RTTVAR term that decays to zero is rounded up to G (RFC 6298 4)") {
  tcp::config cfg = test_config();
  cfg.rto_min = milliseconds(1);
  cfg.quickack = true;
  harness h(cfg, cfg);
  h.connect();
  const auto data = pattern(10, 3);
  for (int i = 0; i < 100; ++i) { // the same RTT every time: RTTVAR shrinks by 1/4 a sample
    h.c[0].write(data);
    REQUIRE(h.run_until([&] { return h.c[0].unsent_or_unacked() == 0; }));
  }
  CHECK(h.c[0].stats().srtt == milliseconds(10));
  CHECK(h.c[0].stats().rto == milliseconds(11)); // SRTT + G (1 ms), not SRTT
}

TEST_CASE("tcp: RTO backoff stops at rto_max (RFC 6298 2.5, 5.5)") {
  tcp::config cfg = test_config();
  cfg.rto_max = milliseconds(500);
  harness h(cfg, cfg);
  h.connect();
  h.w.loss = 1.0;
  const auto data = pattern(10, 4);
  h.c[0].write(data);
  REQUIRE(h.run_until([&] { return h.c[0].stats().timeouts >= 6; }));
  CHECK(h.c[0].stats().rto == milliseconds(500)); // 200 ms doubled would be 12.8 s
}

// --- blind injection (RFC 5961) ----------------------------------------------------------

TEST_CASE("tcp: blind RST, SYN and ACK injection (RFC 5961)") {
  harness h;
  h.connect();
  std::byte buf[16]{};
  h.c[0].write(std::span(buf, 10));
  auto out = h.c[0].next_output(h.now);
  REQUIRE(out.has_value());
  const tcp::segment base = out->seg; // carries side 1's RCV.NXT and SND.NXT
  // A RST outside the window is dropped silently (3.2): no challenge, no reset.
  tcp::segment rst = base;
  rst.flags = tcp::flag::rst;
  rst.payload = {};
  rst.sequence = rst.sequence + 1000000;
  h.c[1].on_segment(rst, h.now);
  CHECK(h.c[1].current() == tcp::state::established);
  CHECK_EQ(h.c[1].stats().challenge_acks, 0u);
  CHECK(!h.c[1].next_output(h.now).has_value());
  // A SYN in a synchronized state, in window or not, gets a challenge ACK (4.2).
  tcp::segment syn = base;
  syn.flags = tcp::flag::syn;
  syn.payload = {};
  h.c[1].on_segment(syn, h.now);
  CHECK(h.c[1].current() == tcp::state::established);
  CHECK_EQ(h.c[1].stats().challenge_acks, 1u);
  auto ack = h.c[1].next_output(h.now);
  REQUIRE(ack.has_value());
  CHECK(ack->seg.flags == tcp::flag::ack);
  // An ACK older than SND.UNA - MAX.SND.WND is dropped with a challenge (5.2).
  tcp::segment old = base;
  old.payload = {};
  old.acknowledgment = old.acknowledgment - 1000000;
  h.c[1].on_segment(old, h.now);
  CHECK_EQ(h.c[1].stats().challenge_acks, 2u);
  // A RST at exactly RCV.NXT resets the connection (3.2 step 2).
  rst.sequence = base.sequence;
  h.c[1].on_segment(rst, h.now);
  CHECK(h.c[1].current() == tcp::state::closed);
}

TEST_CASE("tcp: data with too old an ACK is dropped with a challenge (RFC 5961 5, 6)") {
  harness h;
  h.connect();
  const auto d = pattern(100, 20);
  h.c[0].write(d);
  auto out = h.c[0].next_output(h.now);
  REQUIRE(out.has_value());
  std::vector<std::byte> payload(out->payload_length);
  h.c[0].copy_payload(*out, payload);
  tcp::segment s = out->seg;
  s.payload = payload;
  s.acknowledgment = s.acknowledgment - 1000000; // below SND.UNA - MAX.SND.WND: injected
  h.c[1].on_segment(s, h.now);
  CHECK_EQ(h.c[1].readable_bytes(), 0u); // the data is not taken
  CHECK_EQ(h.c[1].stats().challenge_acks, 1u);
  auto ack = h.c[1].next_output(h.now);
  REQUIRE(ack.has_value());
  CHECK(ack->seg.acknowledgment == out->seg.sequence); // RCV.NXT did not move
  s.acknowledgment = out->seg.acknowledgment;          // the genuine segment is taken
  h.c[1].on_segment(s, h.now);
  CHECK_EQ(h.c[1].readable_bytes(), 100u);
}

TEST_CASE("tcp: the challenge ACK budget and window are tunable (RFC 5961 7)") {
  tcp::challenge_limiter lim;
  lim.per_window = 1;
  lim.window = milliseconds(100);
  instant t{};
  CHECK(lim.allow(t));
  CHECK(!lim.allow(t + milliseconds(99)));
  CHECK(lim.allow(t + milliseconds(100)));
  CHECK_EQ(lim.suppressed, 1u);
}
