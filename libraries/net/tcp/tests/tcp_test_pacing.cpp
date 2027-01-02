// tcp_test: the pacing section (pacing, and the SYN cookie and recovery cases that follow
// it). The scaffolding and the list of files are in tcp_test.hpp.
#include "tcp_test.hpp"

// --- pacing (VTR_TCP_PACING: tcp_test_pacing) ---------------------------------------------

#if VTR_TCP_PACING
namespace {
// The times side 0 sent new data (not retransmissions), from index `from` of h.sent[0].
std::vector<instant> new_data_times(const harness& h, std::size_t from = 0) {
  std::vector<instant> t;
  tcp::seq high{0};
  bool any = false;
  for (std::size_t i = from; i < h.sent[0].size(); ++i) {
    const auto& o = h.sent[0][i];
    if (o.payload_length == 0)
      continue;
    const tcp::seq end = o.seg.sequence + static_cast<std::uint32_t>(o.payload_length);
    if (!any || high < end) {
      t.push_back(h.sent_at[0][i]);
      high = end;
      any = true;
    }
  }
  return t;
}
} // namespace

TEST_CASE("tcp: pacing spreads a slow-start window over the RTT at twice cwnd / SRTT") {
  for (const bool on : {false, true}) {
    tcp::config cfg = test_config();
    cfg.pacing = on;
    harness h(cfg, cfg);
    h.w.latency = milliseconds(50); // RTT 100 ms; the SYN gives the first sample
    h.connect();
    const std::size_t first = h.sent[0].size();
    const auto d = pattern(8000, 1);
    REQUIRE(h.c[0].write(d) == 8000);
    // No deadline already past after a send (a wasted wake-up).
    for (int i = 0; h.c[1].readable_bytes() < 8000; ++i) {
      h.flush(0);
      CHECK(h.c[0].next_deadline() > h.now);
      REQUIRE(i < 10000 && h.step());
    }
    const auto t = new_data_times(h, first);
    REQUIRE(t.size() == 8u);
    if (!on) { // the initial window at once
      CHECK(t.back() == t.front());
      CHECK_EQ(h.c[0].stats().pacing_holds, 0u);
      continue;
    }
    // cwnd 10000 in slow start, 200%: 20000 bytes in 100 ms, a segment every 5 ms.
    for (std::size_t i = 1; i < t.size(); ++i) {
      const auto gap = t[i] - t[i - 1];
      CHECK(gap >= microseconds(4900));
      CHECK(gap <= microseconds(5100));
    }
    CHECK_EQ(h.c[0].stats().pacing_holds, 7u); // each held once
  }
}

TEST_CASE("tcp: a pacing hold the window then closes on does not leave a timer behind; "
          "an abort clears it") {
  tcp::config cfg = test_config();
  cfg.pacing = true;
  cfg.pacing_ss_percent = 1; // a segment every 10 RTTs at cwnd 10: holds that outlast an RTT
  harness h(cfg, cfg);
  h.w.latency = milliseconds(50);
  h.connect();
  const auto d = pattern(3000, 2);
  REQUIRE(h.c[0].write(d) == 3000);
  h.flush(0); // the first segment; the second held about 1 s
  REQUIRE(h.c[0].stats().pacing_holds == 1u);
  const instant held = h.now + seconds(1); // 1000 bytes at 1% of 10000 bytes / 100 ms
  // The peer acknowledges it with a zero window (a shrink, RFC 9293 3.8.6.2.2): window
  // probes follow, the pacing time passing with nothing it may send.
  h.w.on_way.clear();
  peer_ack(h, tcp::seq{2001}, 0);
  REQUIRE(h.run_until([&] { return h.c[0].stats().window_probes >= 2; }, 1000));
  CHECK(h.now > held);
  CHECK(h.c[0].next_deadline() > h.now);

  harness g(cfg, cfg);
  g.w.latency = milliseconds(50);
  g.connect();
  REQUIRE(g.c[0].write(d) == 3000);
  g.flush(0);
  REQUIRE(g.c[0].stats().pacing_holds == 1u);
  g.c[0].abort();
  CHECK(g.c[0].next_deadline() == instant::max());
}

TEST_CASE("tcp: paced transfers under loss and reordering complete, both ways, every seed") {
  // 300 seeds, in which some 15 connections lose their first SYN; 3000 held too.
  for (unsigned seed = 1; seed <= 300; ++seed) {
    tcp::config cfg = rack_config();
    cfg.pacing = true;
    harness h(cfg, cfg, 16384, 16384, 16384);
    h.w.rng.seed(seed);
    h.w.latency = milliseconds(20);
    h.w.loss = 0.05;
    h.w.reorder = 0.1;
    h.connect();
    const auto d = pattern(200000, seed);
    std::vector<std::byte> got0, got1;
    REQUIRE(transfer(h, 0, d, got1));
    REQUIRE(transfer(h, 1, d, got0));
    CHECK(got1 == d);
    CHECK(got0 == d);
    CHECK(h.c[0].stats().pacing_holds > 0u);
  }
}
#endif

TEST_CASE("tcp: SYN cookie MSS index: the largest table value not above the SYN's MSS") {
  tcp::segment s;
  s.mss = 0;
  CHECK_EQ(tcp::cookie_mss_values[tcp::cookie_mss_index(s)], 536); // no option: 536
  s.mss = 536;
  CHECK_EQ(tcp::cookie_mss_values[tcp::cookie_mss_index(s)], 536);
  // Below 536: never above what the peer allowed (P9T-8), 64, the default floor.
  s.mss = 535;
  CHECK_EQ(tcp::cookie_mss_values[tcp::cookie_mss_index(s)], 64);
  s.mss = 100;
  CHECK_EQ(tcp::cookie_mss_values[tcp::cookie_mss_index(s)], 64);
  s.mss = 1;
  CHECK_EQ(tcp::cookie_mss_values[tcp::cookie_mss_index(s)], 64);
  s.mss = 1460;
  CHECK_EQ(tcp::cookie_mss_values[tcp::cookie_mss_index(s)], 1460);
  s.mss = 1459;
  CHECK_EQ(tcp::cookie_mss_values[tcp::cookie_mss_index(s)], 1440);
  s.mss = 9000;
  CHECK_EQ(tcp::cookie_mss_values[tcp::cookie_mss_index(s)], 8960);
  s.mss = 1200;
  CHECK_EQ(tcp::cookie_mss_values[tcp::cookie_mss_index(s)], 1200);
}

#if VTR_TCP_TIMESTAMPS
TEST_CASE("tcp: a SYN cookie's TSval carries the client's options, never ahead of the clock") {
  tcp::config cfg = test_config();
  cfg.timestamps = true;
#if VTR_TCP_ECN
  cfg.ecn = tcp::config::ecn_use::accept;
#endif
  for (int ws = -1; ws <= 14; ++ws)
    for (int bits = 0; bits < 4; ++bits)
      for (const std::int64_t ms : {0LL, 63LL, 64LL, 100LL, 1000127LL, 4294967295LL}) {
        tcp::segment syn;
        syn.flags = tcp::flag::syn;
        syn.sequence = tcp::seq{100};
        syn.wscale = static_cast<std::int8_t>(ws);
        syn.has_ts = true;
        syn.tsval = 77;
        syn.mss = 1460;
#if VTR_TCP_SACK
        syn.sack_permitted = (bits & 1) != 0;
#endif
#if VTR_TCP_ECN
        if (bits & 2)
          syn.flags |= tcp::flag::ece | tcp::flag::cwr;
#endif
        const instant now{ms * 1'000'000};
        const std::uint32_t off = 12345;
        const auto sa =
            tcp::cookie_syn_ack(syn, tcp::seq{9000}, receiving(1u << 20, cfg), now, off);
        const auto clock = static_cast<std::uint32_t>(ms) + off;
        REQUIRE(sa.has_ts);
        CHECK(clock - sa.tsval < 128u); // at most 127 ms behind, never ahead
        CHECK_EQ(sa.tsecr, 77u);
        CHECK_EQ(sa.window, 65535); // unscaled in a SYN
        CHECK_EQ(sa.mss, cfg.mss);
        CHECK(sa.acknowledgment == tcp::seq{101});
        CHECK_EQ(sa.wscale, ws >= 0 ? 5 : -1); // 1 MiB: shift 5 (65535 << 4 is short)
        tcp::segment ack;
        ack.flags = tcp::flag::ack;
        ack.sequence = tcp::seq{101};
        ack.acknowledgment = tcp::seq{9001};
        ack.has_ts = true;
        ack.tsval = 78;
        ack.tsecr = sa.tsval;
        const auto back = tcp::cookie_syn(ack, tcp::cookie_mss_index(syn));
        CHECK_EQ(back.wscale, ws);
        CHECK(back.sequence == tcp::seq{100});
        CHECK_EQ(back.mss, 1460);
        CHECK_EQ(back.tsval, 78u);
#if VTR_TCP_SACK
        CHECK_EQ(back.sack_permitted, (bits & 1) != 0);
        CHECK_EQ(sa.sack_permitted, (bits & 1) != 0);
#endif
#if VTR_TCP_ECN
        CHECK_EQ(back.has(tcp::flag::ece) && back.has(tcp::flag::cwr), (bits & 2) != 0);
        CHECK_EQ(sa.has(tcp::flag::ece), (bits & 2) != 0);
#endif
      }
}

TEST_CASE("tcp: a connection from a SYN cookie takes the ACK's data and options, and no RTT "
          "sample from the encoded TSval") {
  tcp::config cfg = test_config();
  cfg.timestamps = true;
  harness h(cfg, cfg);
  h.w.latency = milliseconds(50);
  // Side 0 is the client: its SYN, answered by a cookie SYN-ACK built for side 1.
  h.c[0].open_active(tcp::seq{1000}, h.now, 0);
  auto syn = h.c[0].next_output(h.now);
  REQUIRE(syn.has_value());
  h.now = h.now + milliseconds(50);
  const auto sa = tcp::cookie_syn_ack(syn->seg, tcp::seq{5000}, receiving(8192, cfg), h.now, 0);
  h.now = h.now + milliseconds(50);
  h.c[0].on_segment(sa, h.now);
  REQUIRE(h.c[0].current() == tcp::state::established);
  const auto d = pattern(300, 9);
  REQUIRE(h.c[0].write(d) == 300);
  auto ack = h.c[0].next_output(h.now);
  REQUIRE(ack.has_value());
  REQUIRE(ack->payload_length == 300u); // the handshake's ACK carries the data
  std::vector<std::byte> payload(300);
  h.c[0].copy_payload(*ack, payload);
  ack->seg.payload = payload;
  h.now = h.now + milliseconds(50);
  h.c[1].open_from_cookie(tcp::cookie_syn(ack->seg, tcp::cookie_mss_index(syn->seg)), ack->seg,
                          h.now, 0);
  CHECK(h.c[1].current() == tcp::state::established);
  CHECK(h.c[1].timestamps_on());
  CHECK_EQ(h.c[1].readable_bytes(), 300u);
  CHECK(h.c[1].stats().srtt == duration{}); // no sample: the echoed TSval was not the time
  // And it carries on as any connection does.
  std::vector<std::byte> got;
  REQUIRE(transfer(h, 1, pattern(20000, 3), got));
  CHECK(got == pattern(20000, 3));
  CHECK(h.c[1].stats().srtt > milliseconds(50));
}
#endif

#if VTR_TCP_PACING
TEST_CASE("tcp: pacing does not hold a fast retransmission") {
  tcp::config cfg = test_config();
  cfg.pacing = true;
  cfg.pacing_ss_percent = 20; // new data far apart: a held retransmission would wait
  harness h(cfg, cfg, 8192, 1u << 16, 1u << 16);
  h.w.latency = milliseconds(50);
  h.connect();
  h.w.drop_nth = 3;
  const auto d = pattern(1 << 16, 5);
  REQUIRE(h.c[0].write(d) > 0);
  REQUIRE(h.run_until([&] { return h.c[0].stats().fast_retransmits == 1; }));
  const std::size_t n = h.sent[0].size();
  h.flush(0);
  REQUIRE(h.sent[0].size() > n);
  CHECK(h.sent[0][n].seg.sequence == tcp::seq{1001 + 2 * 1000}); // the third segment
  CHECK(h.sent_at[0][n] == h.now);
}

TEST_CASE("tcp: pacing in congestion avoidance runs at 1.2 cwnd / SRTT; a retransmission is "
          "not held") {
  tcp::config cfg = test_config();
  cfg.pacing = true;
  harness h(cfg, cfg, 8192, 1u << 20, 1u << 20);
  h.w.latency = milliseconds(50);
  h.connect();
  h.w.drop_nth = 60;
  const auto d = pattern(1 << 20, 4);
  std::size_t off = 0;
  std::byte buf[4096];
  auto step = [&] {
    off += h.c[0].write(std::span(d).subspan(off % d.size()));
    while (h.c[1].read(buf) > 0) {
    }
    return h.step();
  };
  // The retransmission leaves with the third duplicate ACK, while new data is held.
  for (int i = 0; h.c[0].stats().fast_retransmits == 0; ++i)
    REQUIRE(i < 1000000 && step());
  const std::size_t n = h.sent[0].size();
  h.flush(0);
  REQUIRE(h.sent[0].size() > n);
  tcp::seq high = h.sent[0][0].seg.sequence;
  for (std::size_t i = 0; i < n; ++i)
    if (high < h.sent[0][i].seg.sequence)
      high = h.sent[0][i].seg.sequence;
  CHECK(h.sent[0][n].payload_length > 0);
  CHECK(h.sent[0][n].seg.sequence < high); // a retransmission
  CHECK(h.sent_at[0][n] == h.now);
  // Recovery over: cwnd == ssthresh, congestion avoidance.
  for (int i = 0;
       h.c[0].cwnd() != h.c[0].congestion().ssthresh() || h.c[0].stats().fast_retransmits == 0; ++i)
    REQUIRE(i < 1000000 && step());
  const std::size_t from = h.sent[0].size();
  // Three RTTs: the ACK clock spaces most sends; where it runs ahead, pacing holds them to a
  // segment every 1000 * SRTT / (1.2 cwnd), cwnd growing over the interval (so between
  // the gaps at its last and its first value).
  const double cwnd0 = h.c[0].cwnd(), srtt = static_cast<double>(h.c[0].stats().srtt.ns);
  const instant until = h.now + milliseconds(300);
  while (h.now < until)
    REQUIRE(step());
  const double cwnd1 = h.c[0].cwnd();
  const auto t = new_data_times(h, from);
  REQUIRE(t.size() > 20u);
  double shortest = 1e18;
  for (std::size_t i = 1; i < t.size(); ++i)
    shortest = std::min(shortest, static_cast<double>((t[i] - t[i - 1]).ns));
  CHECK(shortest >= 1000 * srtt * 100 / (cwnd1 * 120) * 0.95);
  CHECK(shortest <= 1000 * srtt * 100 / (cwnd0 * 120) * 1.05);
  CHECK_EQ(h.c[0].stats().timeouts, 0u);
}
#endif

TEST_CASE("tcp: reno partial-ACK deflation adds back one SMSS and keeps at least one") {
  tcp::reno r;
  r.init(1000, 10);
  r.on_triple_dup_ack(10000, 1000); // cwnd 8000
  r.on_partial_ack(500, 1000);      // under one SMSS: no add-back
  CHECK_EQ(r.window(), 7500u);
  r.on_partial_ack(3000, 1000);
  CHECK_EQ(r.window(), 5500u);
  r.on_partial_ack(100000, 1000);
  CHECK_EQ(r.window(), 1000u);
}

TEST_CASE("tcp: duplicate ACKs below recover after a timeout start no fast retransmit (RFC 6582)") {
  harness h;
  h.connect();
  const auto data = pattern(5000, 4);
  h.c[0].write(data);
  h.flush(0);
  REQUIRE(h.w.on_way.size() == 5u);
  std::vector<packet> held(h.w.on_way.begin() + 1, h.w.on_way.begin() + 4); // segments 2 to 4
  h.w.on_way.clear();
  h.now = h.c[0].next_deadline(); // the RTO: segment 1 and the rest are lost
  h.c[0].on_timer(h.now);
  CHECK_EQ(h.c[0].stats().timeouts, 1u);
  h.flush(0); // segment 1 again, lost too
  h.w.on_way.clear();
  for (auto& p : held) {
    auto s = tcp::parse(p.bytes, A, B, true);
    REQUIRE(s.has_value());
    h.c[1].on_segment(*s, h.now);
    h.flush(1); // a duplicate ACK for segment 1
  }
  REQUIRE(h.w.on_way.size() == 3u);
  for (auto& p : h.w.on_way) {
    auto s = tcp::parse(p.bytes, B, A, true);
    REQUIRE(s.has_value());
    h.c[0].on_segment(*s, h.now);
  }
  h.w.on_way.clear();
  CHECK_EQ(h.c[0].stats().dup_acks, 3u);
  CHECK_EQ(h.c[0].stats().fast_retransmits, 0u);
}
