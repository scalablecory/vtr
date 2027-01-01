// tcp_test: connection basics, path MTU and loss recovery; zero window and the persist
// timer; resets, silent peers and malformed segments; zero-copy receive and send. The
// scaffolding and the list of files are in tcp_test.hpp.
#include "tcp_test.hpp"

// --- connection basics, path MTU and loss recovery ---------------------------------------

TEST_CASE("tcp: sequence comparison wraps") {
  tcp::seq a{0xfffffff0u}, b{0x10};
  CHECK(a < b);
  CHECK(b > a);
  CHECK_EQ(b - a, 0x20);
  CHECK(tcp::in_range(tcp::seq{2}, a, b));
}

namespace {
// sizeof(tcp::connection) on LP64 for each build tcp_test is compiled in, keyed by the
// features (VTR_TCP_TIMESTAMPS, SACK, ECN, RACK, CUBIC, PACING). The README quotes the
// default and every-feature-off rows; a feature that grows a field changes its row here.
struct build_size {
  int ts, sack, ecn, rack, cubic, pacing;
  std::size_t bytes;
};
constexpr build_size connection_sizes[] = {
    {1, 1, 1, 1, 0, 0, 1488}, // the default (tcp_test)
    {0, 0, 0, 0, 0, 0, 848},  // every feature off (tcp_test_minimal)
    {0, 1, 1, 1, 0, 0, 1432}, // tcp_test_no_timestamps
    {1, 1, 1, 0, 0, 0, 1000}, // tcp_test_no_rack
    {1, 1, 1, 1, 1, 0, 1536}, // tcp_test_cubic
    {1, 1, 1, 1, 0, 1, 1528}, // tcp_test_pacing
};
} // namespace

TEST_CASE("tcp: connection's size is the one recorded for this build") {
  if constexpr (sizeof(void*) != 8) {
    SKIP("the sizes are recorded for LP64");
  } else {
    const build_size* row = nullptr;
    for (const auto& r : connection_sizes)
      if (r.ts == VTR_TCP_TIMESTAMPS && r.sack == VTR_TCP_SACK && r.ecn == VTR_TCP_ECN &&
          r.rack == VTR_TCP_RACK && r.cubic == VTR_TCP_CUBIC && r.pacing == VTR_TCP_PACING)
        row = &r;
    std::printf("tcp_test: features %d%d%d%d%d%d, sizeof(connection) %zu\n", VTR_TCP_TIMESTAMPS,
                VTR_TCP_SACK, VTR_TCP_ECN, VTR_TCP_RACK, VTR_TCP_CUBIC, VTR_TCP_PACING,
                sizeof(tcp::connection));
    REQUIRE(row != nullptr); // a build tcp_test runs in has a row
    CHECK_EQ(sizeof(tcp::connection), row->bytes);
  }
}

TEST_CASE("tcp: handshake, bidirectional transfer and orderly close") {
  harness h;
  h.connect();
  CHECK_EQ(h.c[0].peer_mss(), 1000);
  auto d1 = pattern(100000, 1), d2 = pattern(30000, 2);
  std::vector<std::byte> g1, g2;
  REQUIRE(transfer(h, 0, d1, g1));
  REQUIRE(transfer(h, 1, d2, g2));
  CHECK(g1 == d1);
  CHECK(g2 == d2);
  h.c[0].shutdown_write();
  REQUIRE(h.run_until([&] { return h.c[1].eof(); }));
  CHECK(h.c[1].current() == tcp::state::close_wait);
  h.c[1].shutdown_write();
  REQUIRE(
      h.run_until([&] { return h.c[1].finished() && h.c[0].current() == tcp::state::time_wait; }));
  CHECK(!h.c[1].error().has_value());
  REQUIRE(h.run_until([&] { return h.c[0].finished(); }));
  CHECK(h.now >= instant{seconds(60).ns});
}

TEST_CASE("tcp: a lower path MTU shrinks segments at once; a higher one restores the MSS") {
  harness h;
  h.connect();
  CHECK_EQ(h.c[0].peer_mss(), 1000);
  // Segments of 1000 are in flight when the path turns out to carry 700 (RFC 1191): they
  // are resent from SND.UNA at the new size without waiting for the RTO.
  h.w.max_payload = 660;
  auto d = pattern(20000, 3);
  std::size_t sent = h.c[0].write(d);
  h.flush(0);
  const std::uint32_t cwnd = h.c[0].cwnd();
  h.c[0].set_path_mtu(700);
  CHECK_EQ(h.c[0].peer_mss(), 660);
  CHECK_EQ(h.c[0].stats().mss_decreases, 1u);
  CHECK_EQ(h.c[0].cwnd(), cwnd / 1000 * 660); // as many segments as before, not more
  std::vector<std::byte> got;
  std::byte buf[700];
  REQUIRE(h.run_until([&] {
    if (sent < d.size())
      sent += h.c[0].write(std::span(d).subspan(sent));
    std::size_t n;
    while ((n = h.c[1].read(buf)) > 0)
      got.insert(got.end(), buf, buf + n);
    return got.size() >= d.size();
  }));
  CHECK(got == d);
  CHECK_EQ(h.c[0].stats().timeouts, 0u);
  // Never below 536 (RFC 1122 3.3.3), and back up to the negotiated MSS, not beyond.
  h.c[0].set_path_mtu(100);
  CHECK_EQ(h.c[0].peer_mss(), 536);
  h.c[0].set_path_mtu(9000);
  CHECK_EQ(h.c[0].peer_mss(), 1000);
  CHECK_EQ(h.c[0].stats().mss_decreases, 2u);
}

TEST_CASE("tcp: on an interface MTU under 576 no segment exceeds it (RFC 9293 3.7.1 MMS_S)") {
  // The host sets config::mss from its interface: MTU 300 (a DHCP option 26 may give 68
  // to 575) leaves 260. A peer that sends no MSS option would get 536, and an ICMP path
  // MTU is floored at 536: both are bounded by what this interface carries.
  std::vector<std::byte> mem(4 * 4096);
  tcp::config cfg = test_config();
  cfg.mss = 260;
  tcp::connection c;
  c.reset({mem.data(), 4096}, {mem.data() + 4096, 4096}, cfg);
  tcp::segment syn;
  syn.sequence = tcp::seq{100};
  syn.flags = tcp::flag::syn;
  syn.window = 65535; // no MSS option
  c.open_passive(syn, tcp::seq{5000}, instant{}, 0);
  CHECK_EQ(c.peer_mss(), 260);
  c.set_path_mtu(300);
  CHECK_EQ(c.peer_mss(), 260);
  REQUIRE(c.next_output(instant{}).has_value()); // the SYN-ACK
  tcp::segment ack;
  ack.sequence = tcp::seq{101};
  ack.acknowledgment = tcp::seq{5001};
  ack.flags = tcp::flag::ack;
  ack.window = 65535;
  c.on_segment(ack, instant{});
  REQUIRE(c.current() == tcp::state::established);
  c.set_path_mtu(100); // floored at 536, still above what the interface allows
  CHECK_EQ(c.peer_mss(), 260);
  const auto d = pattern(2000, 9);
  CHECK(c.write(d) > 0);
  std::size_t largest = 0;
  while (auto o = c.next_output(instant{}))
    largest = std::max(largest, o->payload_length);
  CHECK_EQ(largest, 260u);
}

TEST_CASE("tcp: a lower link MTU bounds a live connection under 536; a higher one restores it") {
  harness h;
  h.connect();
  CHECK_EQ(h.c[0].peer_mss(), 1000);
  // Full-sized segments in flight when the interface turns out to carry 300 (DHCP option
  // 26): they are resent at 260 at once, below the 536 an ICMP message may set.
  h.w.max_payload = 260;
  auto d = pattern(8000, 5);
  std::size_t sent = h.c[0].write(d);
  h.flush(0);
  h.c[0].set_link_mtu(300);
  CHECK_EQ(h.c[0].peer_mss(), 260);
  CHECK_EQ(h.c[0].stats().mss_decreases, 1u);
  h.c[0].set_path_mtu(9000); // the path's estimate does not lift the interface's limit
  CHECK_EQ(h.c[0].peer_mss(), 260);
  std::vector<std::byte> got;
  std::byte buf[700];
  REQUIRE(h.run_until([&] {
    if (sent < d.size())
      sent += h.c[0].write(std::span(d).subspan(sent));
    std::size_t n;
    while ((n = h.c[1].read(buf)) > 0)
      got.insert(got.end(), buf, buf + n);
    return got.size() >= d.size();
  }));
  CHECK(got == d);
  CHECK_EQ(h.c[0].stats().timeouts, 0u);
  h.c[0].set_link_mtu(1500);
  CHECK_EQ(h.c[0].peer_mss(), 1000);
}

TEST_CASE("tcp: repeated timeouts of full-sized segments drop the MSS (black hole)") {
  harness h;
  h.connect();
  h.w.max_payload = 600; // the path silently drops anything larger
  auto d = pattern(20000, 4);
  std::vector<std::byte> got;
  REQUIRE(transfer(h, 0, d, got));
  CHECK(got == d);
  CHECK_EQ(h.c[0].peer_mss(), 536);
  CHECK_EQ(h.c[0].stats().black_holes, 1u);
  CHECK(h.c[0].take_mss_reduction());
  CHECK(!h.c[0].take_mss_reduction());
  // With detection off, the same path times the connection out.
  tcp::config off = test_config();
  off.black_hole_timeouts = 0;
  harness h2(off, test_config());
  h2.connect();
  h2.w.max_payload = 600;
  std::vector<std::byte> got2;
  transfer(h2, 0, d, got2);
  CHECK(h2.c[0].error().has_value());
}

TEST_CASE("tcp: an orphaned connection waits a bounded time in FIN-WAIT-2") {
  // The peer acknowledges our FIN but never sends its own (a client that left a kept-alive
  // connection in CLOSE-WAIT). A half-closed connection the application still holds waits
  // as long as it likes; an orphaned one is dropped after orphan_fin_timeout.
  for (bool orphaned : {false, true}) {
    harness h;
    h.connect();
    h.c[0].shutdown_write();
    if (orphaned)
      h.c[0].orphan(h.now);
    REQUIRE(h.run_until([&] { return h.c[1].eof(); }));
    REQUIRE(h.run_until([&] { return h.c[0].current() == tcp::state::fin_wait_2; }));
    const instant entered = h.now;
    h.run_until([&] { return h.c[0].finished(); });
    if (orphaned) {
      CHECK(h.c[0].finished());
      CHECK(h.now >= entered + seconds(60));
      CHECK(h.now < entered + seconds(61));
      CHECK(!h.c[0].error().has_value()); // dropped silently, like TIME-WAIT's end
    } else {
      CHECK(h.c[0].current() == tcp::state::fin_wait_2);
    }
    CHECK(h.c[1].current() == tcp::state::close_wait);
  }
}

TEST_CASE("tcp: sequence numbers wrap during a transfer") {
  harness h;
  h.connect(0xffffff00u, 0xfffffff0u);
  auto d = pattern(50000, 3);
  std::vector<std::byte> g;
  REQUIRE(transfer(h, 0, d, g));
  CHECK(g == d);
  auto d2 = pattern(5000, 4);
  std::vector<std::byte> g2;
  REQUIRE(transfer(h, 1, d2, g2));
  CHECK(g2 == d2);
}

TEST_CASE("tcp: a lost segment is recovered by fast retransmit") {
  harness h;
  h.connect();
  h.w.drop_nth = 3;
  auto d = pattern(40000, 5);
  std::vector<std::byte> g;
  REQUIRE(transfer(h, 0, d, g));
  CHECK(g == d);
  CHECK_EQ(h.w.dropped, 1u);
  CHECK(h.c[0].stats().fast_retransmits >= 1u);
  CHECK_EQ(h.c[0].stats().timeouts, 0u);
  CHECK(h.c[1].stats().out_of_order > 0u);
}

TEST_CASE("tcp: a retransmission takes no bytes with it that were never sent") {
  // A full segment and the short last one are lost, and Nagle's algorithm holds 200 bytes
  // behind them. Resent with the short one they would draw an acknowledgment past SND.MAX,
  // which is refused (RFC 9293 3.10.7.4), and both ends would answer each other until the
  // retransmission timeout.
  for (const bool selective : {false, true}) {
    tcp::config cfg = test_config();
#if VTR_TCP_SACK
    cfg.sack = selective;
#else
    (void)selective;
#endif
    harness h(cfg, cfg);
    h.connect();
    h.w.drop_set = {1, 5};
    const auto d = pattern(4500, 11);
    const std::span all(d);
    REQUIRE(h.c[0].write(all.first(4000)) == 4000u);
    h.flush(0);
    REQUIRE(h.c[0].write(all.subspan(4000, 300)) == 300u);
    h.c[0].push();
    h.flush(0);
    REQUIRE(h.c[0].write(all.subspan(4300)) == 200u);
    h.flush(0);
    REQUIRE(h.w.sent_data == 5u); // the 200 are held
    REQUIRE(h.run_until([&] { return h.c[0].unsent_or_unacked() == 0; }));
    CHECK_EQ(h.w.dropped, 2u);
    CHECK_EQ(h.c[0].stats().fast_retransmits, 1u);
    CHECK_EQ(h.c[0].stats().challenge_acks, 0u);
    CHECK_EQ(h.c[0].stats().timeouts, 0u);
    std::vector<std::byte> g(d.size());
    REQUIRE(h.c[1].read(g) == d.size());
    CHECK(g == d);
  }
}

TEST_CASE("tcp: random loss and reordering still deliver every byte in order") {
  // Even seeds with timestamps: PAWS must not take reordered segments (each carries a
  // TSval no older than the ones the receiver has acknowledged past) for old duplicates.
  for (std::uint64_t seed = 1; seed <= 300; ++seed) {
#if VTR_TCP_TIMESTAMPS
    const tcp::config cfg = seed % 2 == 0 ? ts_config() : test_config();
    harness h(cfg, cfg);
#else
    harness h;
#endif
    h.w.rng.seed(seed);
    h.connect();
    h.w.loss = 0.08;
    h.w.reorder = 0.2;
    auto d = pattern(60000, static_cast<unsigned>(seed));
    std::vector<std::byte> g;
    REQUIRE(transfer(h, 0, d, g));
    if (g != d) {
      std::size_t i = 0;
      while (i < g.size() && i < d.size() && g[i] == d[i])
        ++i;
      std::fprintf(stderr, "seed %llu: got %zu want %zu first diff at %zu\n",
                   (unsigned long long)seed, g.size(), d.size(), i);
    }
    CHECK(g == d);
    CHECK(h.c[0].stats().retransmissions > 0u);
  }
}

// --- zero window and the persist timer ---------------------------------------------------

TEST_CASE("tcp: zero window is probed and reopens when the reader drains") {
  harness h(8192, 2000);
  h.connect();
  auto d = pattern(6000, 6);
  std::size_t sent = h.c[0].write(d);
  CHECK_EQ(sent, 6000u);
  REQUIRE(h.run_until([&] { return h.c[0].send_window() == 0; }));
  // Let several persist intervals pass without reading.
  const instant until = h.now + seconds(5);
  REQUIRE(h.run_until([&] { return h.now >= until; }));
  CHECK(h.c[0].stats().window_probes >= 2u);
  CHECK(!h.c[0].error().has_value());
  std::vector<std::byte> g;
  std::byte buf[512];
  REQUIRE(h.run_until([&] {
    std::size_t n;
    while ((n = h.c[1].read(buf)) > 0)
      g.insert(g.end(), buf, buf + n);
    return g.size() == d.size();
  }));
  CHECK(g == d);
}

// next_probe, close_window and peer_ack, used here and by later sections, are in
// tcp_test.hpp.

TEST_CASE("tcp: a probe the peer accepts with the window reopened resumes sending") {
  harness h(8192, 2000);
  close_window(h);
  const auto probe = next_probe(h);
  REQUIRE(probe.payload_length == 1u);
  peer_ack(h, probe.seg.sequence + 1, 1000);
  CHECK_EQ(h.c[0].stats().challenge_acks, 0u);
  CHECK(h.c[0].send_window() > 0u);
  auto o = h.c[0].next_output(h.now);
  REQUIRE(o.has_value());
  CHECK(o->seg.sequence == probe.seg.sequence + 1);
  CHECK(o->payload_length > 0u);
}

TEST_CASE("tcp: probes the peer accepts with the window still closed advance") {
  harness h(8192, 2000);
  close_window(h);
  auto probe = next_probe(h);
  const tcp::seq first = probe.seg.sequence;
  // More probes than max_retransmissions: accepted probes never time the connection out.
  for (std::uint32_t i = 0; i < 20; ++i) {
    REQUIRE(probe.payload_length == 1u);
    CHECK(probe.seg.sequence == first + i);
    peer_ack(h, probe.seg.sequence + 1, 0);
    CHECK(!h.c[0].next_output(h.now).has_value());
    probe = next_probe(h);
  }
  CHECK_EQ(h.c[0].stats().challenge_acks, 0u);
  CHECK_EQ(h.c[0].stats().timeouts, 0u);
  CHECK(!h.c[0].error().has_value());
}

TEST_CASE("tcp: probes the peer refuses are resent from SND.UNA without timing out") {
  harness h(8192, 2000);
  close_window(h);
  auto probe = next_probe(h);
  const tcp::seq first = probe.seg.sequence;
  for (int i = 0; i < 20; ++i) {
    REQUIRE(probe.payload_length == 1u);
    CHECK(probe.seg.sequence == first);
    peer_ack(h, first, 0);
    CHECK(!h.c[0].next_output(h.now).has_value()); // no fast retransmit, no reply
    probe = next_probe(h);
  }
  CHECK_EQ(h.c[0].stats().fast_retransmits, 0u);
  CHECK_EQ(h.c[0].stats().timeouts, 0u);
  CHECK(!h.c[0].error().has_value());
  // The window opens: sending resumes at SND.UNA.
  peer_ack(h, first, 1000);
  auto o = h.c[0].next_output(h.now);
  REQUIRE(o.has_value());
  CHECK(o->seg.sequence == first);
  CHECK(o->payload_length > 1u);
}

TEST_CASE("tcp: a lost probe is sent again at the next persist expiry") {
  harness h(8192, 2000);
  close_window(h);
  const auto p1 = next_probe(h);
  const auto p2 = next_probe(h); // no answer
  CHECK(p2.seg.sequence == p1.seg.sequence);
  CHECK_EQ(p2.payload_length, 1u);
  CHECK_EQ(h.c[0].stats().timeouts, 0u);
}

TEST_CASE("tcp: a window probe that never leaves is not counted against the peer") {
  // 20 expiries, more than max_retransmissions: with no frame to send from nobody asks for
  // output, or the device refuses what it gives.
  for (const bool refused : {false, true})
    for (const bool fin : {false, true}) {
      harness h(8192, 2000);
      close_window(h);
      if (fin) { // the FIN alone is left, and goes as the probe
        while (h.c[0].unsent_or_unacked() > 0)
          peer_ack(h, next_probe(h).seg.sequence + 1, 0);
        h.c[0].shutdown_write();
        REQUIRE(!h.c[0].next_output(h.now).has_value());
      }
      for (int i = 0; i < 20; ++i) {
        h.now = h.c[0].next_deadline();
        REQUIRE(h.now != instant::max());
        h.c[0].on_timer(h.now);
        if (refused) {
          const auto probe = h.c[0].next_output(h.now);
          REQUIRE(probe.has_value());
          h.c[0].not_sent(*probe);
        }
      }
      CHECK_EQ(h.c[0].probes_unanswered(), 0u);
      REQUIRE(!h.c[0].error().has_value());
      // The device takes frames again: the probe goes at once, and counts.
      const auto probe = h.c[0].next_output(h.now);
      REQUIRE(probe.has_value());
      CHECK_EQ(probe->payload_length, fin ? 0u : 1u);
      CHECK_EQ(h.c[0].probes_unanswered(), 1u);
    }
}

TEST_CASE("tcp: behind a closed window a connection whose device is broken for good ends") {
  for (const bool fin : {false, true}) {
    harness h(8192, 2000);
    close_window(h);
    if (fin) {
      while (h.c[0].unsent_or_unacked() > 0)
        peer_ack(h, next_probe(h).seg.sequence + 1, 0);
      h.c[0].shutdown_write();
    }
    const instant start = h.now;
    unsigned probes = 0;
    while (!h.c[0].error() && probes < 100) {
      h.now = h.c[0].next_deadline();
      REQUIRE(h.now != instant::max());
      h.c[0].on_timer(h.now);
      while (probes < 100) {
        const auto o = h.c[0].next_output(h.now);
        if (!o)
          break;
        h.c[0].not_sent(*o, true);
        if (o->payload_length == 0 && (o->seg.flags & tcp::flag::fin) == 0)
          break; // what acknowledges or resets is tried without end, as the stack does later
        ++probes;
      }
    }
    CHECK(h.c[0].error() == io::error::timed_out);
    CHECK_EQ(probes, tcp::config{}.max_retransmissions); // one for each expiry, as if all were lost
    CHECK(h.now - start > seconds(60));
  }
}

TEST_CASE("tcp: a window closed under data in flight goes to the persist timer") {
  // The peer acknowledges part of what is in flight and shrinks its window to zero: the
  // rest waits for the window instead of timing the connection out.
  harness h(8192, 8192);
  h.connect();
  auto d = pattern(3000, 9);
  REQUIRE(h.c[0].write(d) == d.size());
  auto s1 = h.c[0].next_output(h.now);
  auto s2 = h.c[0].next_output(h.now);
  REQUIRE(s1.has_value());
  REQUIRE(s2.has_value());
  REQUIRE(s1->payload_length > 0u);
  REQUIRE(s2->payload_length > 0u);
  peer_ack(h, s1->seg.sequence + static_cast<std::uint32_t>(s1->payload_length), 0);
  CHECK(!h.c[0].next_output(h.now).has_value());
  for (int i = 0; i < 20; ++i) {
    const auto probe = next_probe(h);
    CHECK(probe.seg.sequence == s2->seg.sequence);
    CHECK_EQ(probe.payload_length, 1u);
    peer_ack(h, s2->seg.sequence, 0);
    CHECK(!h.c[0].next_output(h.now).has_value());
  }
  CHECK_EQ(h.c[0].stats().timeouts, 0u);
  CHECK(!h.c[0].error().has_value());
}

// --- resets, silent peers and malformed segments -----------------------------------------

TEST_CASE("tcp: abort resets the peer") {
  harness h;
  h.connect();
  h.c[0].abort();
  REQUIRE(h.run_until([&] { return h.c[1].finished(); }));
  CHECK(h.c[1].error() == io::error::connection_reset);
  CHECK(h.c[0].error() == io::error::connection_aborted);
}

TEST_CASE("tcp: a peer that falls silent times out after 12 retransmissions") {
  harness h;
  h.connect();
  h.w.loss = 1.0;
  auto d = pattern(100, 7);
  h.c[0].write(d);
  REQUIRE(h.run_until([&] { return h.c[0].finished(); }));
  CHECK(h.c[0].error() == io::error::timed_out);
  CHECK_EQ(h.c[0].stats().timeouts, 12u);
}

TEST_CASE("tcp: RST outside the exact sequence gets a challenge ACK") {
  harness h;
  h.connect();
  tcp::segment rst;
  rst.flags = tcp::flag::rst;
  // In window but not exact.
  auto o = h.c[1].next_output(h.now); // nothing pending
  CHECK(!o.has_value());
  harness h2;
  h2.connect();
  // Build a RST for side 1 with sequence rcv_nxt + 10.
  std::byte buf[64];
  h2.c[0].write(std::span(buf, 10));
  auto out = h2.c[0].next_output(h2.now);
  REQUIRE(out.has_value());
  tcp::segment bad = out->seg;
  bad.flags = tcp::flag::rst;
  bad.sequence = bad.sequence + 5;
  bad.payload = {};
  h2.c[1].on_segment(bad, h2.now);
  CHECK(h2.c[1].current() == tcp::state::established);
  CHECK_EQ(h2.c[1].stats().challenge_acks, 1u);
}

TEST_CASE("tcp: parser rejects malformed headers and bad checksums") {
  std::byte seg[24]{};
  tcp::segment s;
  s.source_port = 1;
  s.destination_port = 2;
  s.flags = tcp::flag::syn;
  s.mss = 1400;
  tcp::write(seg, s, A, B);
  auto p = tcp::parse(seg, A, B, true);
  REQUIRE(p.has_value());
  CHECK_EQ(p->mss, 1400);
  CHECK_EQ(p->wscale, -1);
  seg[5] ^= std::byte{1};
  CHECK(!tcp::parse(seg, A, B, true).has_value());
  // MSS and window scale together; a shift above 14 is treated as 14 (RFC 7323 2.3).
  std::byte seg2[28]{};
  s.wscale = 15;
  REQUIRE(tcp::header_length(s) == 28u);
  tcp::write(seg2, s, A, B);
  auto p2 = tcp::parse(seg2, A, B, true);
  REQUIRE(p2.has_value());
  CHECK_EQ(p2->mss, 1400);
  CHECK_EQ(p2->wscale, 14);
  seg[12] = std::byte{0x10}; // data offset 4 bytes: invalid
  CHECK(!tcp::parse(seg, A, B, false).has_value());
  CHECK(!tcp::parse(std::span(seg, 10), A, B, false).has_value());
}

// --- zero-copy receive and send; segments the host refused -------------------------------

TEST_CASE("tcp: in-order data goes straight into an offered sink while the ring is empty") {
  auto nd = test_config();
  nd.nodelay = true; // the small tail is not held behind a lost segment
  harness h(nd, test_config());
  h.connect();
  // 2,500 bytes: three segments of 1000, 1000 and 500. A 1,200-byte sink takes the first
  // segment and part of the second; the rest goes to the ring, in order behind it.
  std::vector<std::byte> sink(1200);
  h.c[1].offer_sink(sink);
  auto d = pattern(2500, 21);
  h.c[0].write(d);
  h.flush(0);
  REQUIRE(h.run_until([&] { return h.c[1].sunk() + h.c[1].readable_bytes() == 2500; }));
  CHECK_EQ(h.c[1].sunk(), 1200u);
  CHECK_EQ(h.c[1].stats().direct_bytes, 1200u);
  CHECK_EQ(h.c[1].readable_bytes(), 1300u);
  CHECK_EQ(h.c[1].take_sunk(), 1200u);
  CHECK_EQ(h.c[1].sunk(), 0u);
  std::vector<std::byte> got(sink);
  std::vector<std::byte> rest(1300);
  CHECK_EQ(h.c[1].read(rest), 1300u);
  got.insert(got.end(), rest.begin(), rest.end());
  CHECK(got == d);
  // With data in the ring, or for out-of-order data, the sink is not used.
  h.c[1].offer_sink(sink);
  h.w.drop_nth = h.w.sent_data + 1; // lose the next data segment from side 0
  auto e = pattern(1500, 22);
  h.c[0].write(e);
  h.flush(0);
  REQUIRE(h.run_until([&] { return h.c[1].stats().out_of_order > 0; }));
  CHECK_EQ(h.c[1].sunk(), 0u);
  REQUIRE(h.run_until([&] { return h.c[1].sunk() + h.c[1].readable_bytes() == 1500; }));
  // The retransmitted first segment is in order with an empty ring: it may go to the sink,
  // and the out-of-order rest follows in the ring.
  const std::size_t direct = h.c[1].take_sunk();
  std::vector<std::byte> got2(sink.begin(), sink.begin() + static_cast<std::ptrdiff_t>(direct));
  std::vector<std::byte> rest2(1500 - direct);
  CHECK_EQ(h.c[1].read(rest2), 1500 - direct);
  got2.insert(got2.end(), rest2.begin(), rest2.end());
  CHECK(got2 == e);
}

TEST_CASE("tcp: lent send buffers are sent in order, retransmitted, released on ACK or abort") {
  harness h;
  h.connect();
  // Copied, lent, copied, lent: the peer reads them in write order. The first lent span is
  // in the segment that gets lost, so it is retransmitted from the lent memory.
  auto a = pattern(700, 31), b = pattern(2500, 32), c = pattern(300, 33), d = pattern(1800, 34);
  h.w.drop_nth = h.w.sent_data + 1;
  CHECK_EQ(h.c[0].write(a), 700u);
  CHECK(h.c[0].write_external(b, 4));
  CHECK_EQ(h.c[0].write(c), 300u);
  CHECK(h.c[0].write_external(d, 2));
  CHECK_EQ(h.c[0].unsent_or_unacked(), 5300u);
  CHECK(!h.c[0].take_released()); // nothing acknowledged yet
  h.flush(0);
  std::vector<std::byte> got;
  REQUIRE(h.run_until([&] {
    std::byte buf[4096];
    for (std::size_t n; (n = h.c[1].read(buf)) > 0;)
      got.insert(got.end(), buf, buf + n);
    return got.size() == 5300 && h.c[0].unsent_or_unacked() == 0;
  }));
  CHECK(h.c[0].stats().retransmissions > 0u);
  std::vector<std::byte> want(a);
  want.insert(want.end(), b.begin(), b.end());
  want.insert(want.end(), c.begin(), c.end());
  want.insert(want.end(), d.begin(), d.end());
  CHECK(got == want);
  // Both tokens came back once everything was acknowledged.
  unsigned mask = 0;
  while (auto t = h.c[0].take_released())
    mask |= 1u << *t;
  CHECK_EQ(mask, (1u << 4) | (1u << 2));
  // The send buffer has eight ranges; a full one refuses more lent spans.
  auto e = pattern(10, 35);
  unsigned taken = 0;
  for (std::uint16_t t = 0; t < 10; ++t)
    taken += h.c[0].write_external(e, t) ? 1 : 0;
  CHECK_EQ(taken, 8u);
  CHECK(!h.c[0].external_room());
  // Abort releases every lent span at once.
  h.c[0].abort();
  unsigned released = 0;
  while (h.c[0].take_released())
    ++released;
  CHECK_EQ(released, 8u);
}

TEST_CASE("tcp: a segment the host did not send is produced again, not left to the RTO") {
  harness h;
  // SYN.
  h.c[0].open_active({1000}, h.now, 0);
  auto syn = h.c[0].next_output(h.now);
  REQUIRE(syn.has_value());
  h.c[0].not_sent(*syn);
  auto syn2 = h.c[0].next_output(h.now);
  REQUIRE(syn2.has_value());
  CHECK((syn2->seg.flags & tcp::flag::syn) != 0);
  CHECK(syn2->seg.sequence == syn->seg.sequence);
}

TEST_CASE("tcp: refused data, FIN and ACK segments are taken back in order") {
  harness h;
  h.connect();
  REQUIRE(h.run_until([&] { return h.c[0].current() == tcp::state::established; }));
  h.flush(0);
  h.flush(1);
  auto d = pattern(3000, 41);
  CHECK_EQ(h.c[0].write(d), 3000u);
  auto first = h.c[0].next_output(h.now);
  auto second = h.c[0].next_output(h.now);
  REQUIRE(first.has_value());
  REQUIRE(second.has_value());
  REQUIRE(second->payload_length > 0);
  // The device refuses the second: it comes back, same sequence, same length.
  h.c[0].not_sent(*second);
  auto again = h.c[0].next_output(h.now);
  REQUIRE(again.has_value());
  CHECK(again->seg.sequence == second->seg.sequence);
  CHECK_EQ(again->payload_length, second->payload_length);
  CHECK_EQ(h.c[0].stats().not_sent, 1u);
  CHECK_EQ(h.c[0].stats().timeouts, 0u);
  // Drain the rest, then a FIN that is refused is produced again.
  while (h.c[0].next_output(h.now)) {
  }
  h.c[0].shutdown_write();
  auto fin = h.c[0].next_output(h.now);
  REQUIRE(fin.has_value());
  REQUIRE((fin->seg.flags & tcp::flag::fin) != 0);
  h.c[0].not_sent(*fin);
  auto fin2 = h.c[0].next_output(h.now);
  REQUIRE(fin2.has_value());
  CHECK((fin2->seg.flags & tcp::flag::fin) != 0);
  CHECK(fin2->seg.sequence == fin->seg.sequence);
}

TEST_CASE("tcp: a FIN queued with the last data rides on its segment") {
  harness h;
  h.connect();
  REQUIRE(h.run_until([&] { return h.c[0].current() == tcp::state::established; }));
  h.flush(0);
  h.flush(1);
  auto d = pattern(100, 43);
  CHECK_EQ(h.c[0].write(d), 100u);
  h.c[0].shutdown_write();
  auto o = h.c[0].next_output(h.now);
  REQUIRE(o.has_value());
  CHECK_EQ(o->payload_length, 100u);
  CHECK((o->seg.flags & tcp::flag::fin) != 0);
  CHECK(!h.c[0].next_output(h.now).has_value()); // no separate FIN segment
  // Refused by the device, the same segment (data and FIN) comes back.
  h.c[0].not_sent(*o);
  auto again = h.c[0].next_output(h.now);
  REQUIRE(again.has_value());
  CHECK_EQ(again->payload_length, 100u);
  CHECK((again->seg.flags & tcp::flag::fin) != 0);
  h.c[0].not_sent(*again);
  // Delivered, the peer reads the data, then EOF.
  REQUIRE(h.run_until([&] { return h.c[1].eof() && h.c[1].readable_bytes() == 100; }));
  std::vector<std::byte> got(100);
  CHECK_EQ(h.c[1].read(got), 100u);
  CHECK(got == d);
  CHECK_EQ(h.data_segments[0], 1u);
  REQUIRE(h.run_until([&] { return h.c[0].current() == tcp::state::fin_wait_2; }));
}

TEST_CASE("tcp: a FIN that does not fit the window follows the last data on its own") {
  harness h(8192, 500); // the peer offers a 500-byte window
  h.connect();
  REQUIRE(h.run_until([&] { return h.c[0].current() == tcp::state::established; }));
  h.flush(0);
  h.flush(1);
  auto d = pattern(500, 44);
  CHECK_EQ(h.c[0].write(d), 500u);
  h.c[0].shutdown_write();
  h.flush(0); // the data fills the window: the FIN does not ride, nor go outside it
  CHECK_EQ(h.data_segments[0], 1u);
  CHECK_EQ(h.data_fin_segments[0], 0u);
  CHECK((h.last[0].flags & tcp::flag::fin) == 0);
  // The peer does not read, so the data's ACK closes its window: the FIN follows on its
  // own as the zero-window probe at the persist timer, which the peer accepts.
  REQUIRE(h.run_until([&] { return (h.last[0].flags & tcp::flag::fin) != 0; }));
  CHECK_EQ(h.data_segments[0], 1u);
  CHECK_EQ(h.c[0].stats().window_probes, 1u);
  REQUIRE(h.run_until([&] { return h.c[1].current() == tcp::state::close_wait; }));
}

TEST_CASE("tcp: the last data and its FIN, lost together, are retransmitted together") {
  harness h;
  h.connect();
  REQUIRE(h.run_until([&] { return h.c[0].current() == tcp::state::established; }));
  h.flush(0);
  h.flush(1);
  h.w.drop_nth = 3; // the third data segment: the last, carrying the FIN
  auto d = pattern(3000, 45);
  CHECK_EQ(h.c[0].write(d), 3000u);
  h.c[0].shutdown_write();
  h.flush(0);
  CHECK_EQ(h.data_segments[0], 3u);
  CHECK_EQ(h.data_fin_segments[0], 1u);
  REQUIRE(h.run_until([&] { return h.c[1].eof() && h.c[1].readable_bytes() == 3000; }));
  CHECK_EQ(h.w.dropped, 1u);
  CHECK_EQ(h.data_segments[0], 4u);     // one retransmission,
  CHECK_EQ(h.data_fin_segments[0], 2u); // data and FIN in one segment again
  CHECK(h.c[0].stats().retransmissions >= 1u);
  std::vector<std::byte> got(3000);
  CHECK_EQ(h.c[1].read(got), 3000u);
  CHECK(got == d);
}

TEST_CASE("tcp: a refused pure ACK is owed again") {
  harness h;
  h.connect();
  REQUIRE(h.run_until([&] { return h.c[0].current() == tcp::state::established; }));
  auto e = pattern(100, 42);
  CHECK_EQ(h.c[1].write(e), 100u);
  h.flush(1);
  // Deliver the data without letting side 0 answer yet.
  REQUIRE(!h.w.on_way.empty());
  packet p = std::move(h.w.on_way.back());
  h.w.on_way.pop_back();
  h.now = p.at;
  auto s = tcp::parse(p.bytes, A, B, true);
  REQUIRE(s.has_value());
  h.c[0].on_segment(*s, h.now);
  const instant later = h.now + seconds(1); // past the delayed-ACK deadline
  h.c[0].on_timer(later);
  auto ack = h.c[0].next_output(later);
  REQUIRE(ack.has_value());
  CHECK_EQ(ack->payload_length, 0u);
  CHECK(!h.c[0].next_output(later).has_value());
  h.c[0].not_sent(*ack);
  auto ack2 = h.c[0].next_output(later);
  REQUIRE(ack2.has_value());
  CHECK(ack2->seg.acknowledgment == ack->seg.acknowledgment);
}

TEST_CASE("tcp: after more than 2 GiB without a loss, three duplicate ACKs still start recovery") {
  harness h(test_config(), test_config(), 8192, 32768, 32768);
  h.connect();
  const tcp::seq una = send_half_the_space(h);
  h.c[0].write(pattern(5000, 9));
  while (h.c[0].next_output(h.now)) {
  }
  for (int i = 0; i < 3; ++i)
    peer_ack(h, una, h.last[1].window);
  CHECK_EQ(h.c[0].stats().fast_retransmits, 1u);
  const auto again = h.c[0].next_output(h.now);
  REQUIRE(again.has_value());
  CHECK_EQ(again->seg.sequence, una);
}

#if VTR_TCP_ECN
TEST_CASE("tcp: after more than 2 GiB without a cut, an ECE still cuts the congestion window") {
  tcp::config cfg = test_config();
  cfg.ecn = tcp::config::ecn_use::request;
  harness h(cfg, cfg, 8192, 32768, 32768);
  h.connect();
  const tcp::seq una = send_half_the_space(h);
  h.c[0].write(pattern(5000, 9));
  while (h.c[0].next_output(h.now)) {
  }
  const std::uint32_t before = h.c[0].cwnd();
  tcp::segment echo = h.last[1];
  echo.sequence = {5001};
  echo.acknowledgment = una + 1000;
  echo.flags = tcp::flag::ack | tcp::flag::ece;
  h.c[0].on_segment(echo, h.now);
  CHECK_EQ(h.c[0].stats().ecn_reductions, 1u);
  CHECK(h.c[0].cwnd() < before);
}
#endif

TEST_CASE("tcp: reset forgets a previous connection's lent spans; the lender reclaims them") {
  // connection::reset does not hand back tokens: the lender (netstack's release_conn)
  // frees what it lent before reusing the connection, so a stale token never surfaces.
  harness h;
  h.connect();
  auto e = pattern(10, 36);
  for (std::uint16_t t = 0; t < 8; ++t)
    CHECK(h.c[0].write_external(e, t));
  CHECK(!h.c[0].external_room());
  std::vector<std::byte> mem(16384);
  h.c[0].reset({mem.data(), 8192}, {mem.data() + 8192, 8192}, test_config(), nullptr);
  CHECK(!h.c[0].take_released());
  CHECK_EQ(h.c[0].unsent_or_unacked(), 0u);
  CHECK(h.c[0].write_external(e, 0) == false); // closed: a reset connection takes no data
}
