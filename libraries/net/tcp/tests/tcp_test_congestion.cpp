// tcp_test: explicit congestion notification; congestion control and recovery (Reno,
// NewReno, CUBIC, bursts). The scaffolding and the list of files are in tcp_test.hpp.
#include "tcp_test.hpp"

// --- explicit congestion notification (RFC 3168) ------------------------------------------

#if VTR_TCP_ECN
namespace {
tcp::config ecn_config(tcp::config::ecn_use use) {
  tcp::config cfg = test_config();
  cfg.ecn = use;
  return cfg;
}
constexpr auto ecn_request = tcp::config::ecn_use::request;
constexpr auto ecn_accept = tcp::config::ecn_use::accept;
constexpr auto ecn_off = tcp::config::ecn_use::off;
constexpr unsigned ece_cwr = tcp::flag::ece | tcp::flag::cwr;
// ECE and CWR of a segment.
unsigned ecn_flags(const tcp::segment& s) { return s.flags & ece_cwr; }
} // namespace

TEST_CASE("tcp: ECN is on only for an ECN-setup SYN answered by an ECN-setup SYN-ACK "
          "(RFC 3168 6.1.1)") {
  {
    harness h(ecn_config(ecn_request), ecn_config(ecn_accept));
    h.connect();
    CHECK(h.c[0].ecn_on());
    CHECK(h.c[1].ecn_on());
    CHECK_EQ(ecn_flags(h.sent[0].front().seg), ece_cwr);                  // SYN: both
    CHECK_EQ(ecn_flags(h.sent[1].front().seg), unsigned{tcp::flag::ece}); // SYN-ACK: ECE
  }
  for (const auto& [a, b] : {std::pair{ecn_request, ecn_off}, std::pair{ecn_accept, ecn_accept},
                             std::pair{ecn_off, ecn_request}}) {
    harness h(ecn_config(a), ecn_config(b));
    h.connect();
    CHECK(!h.c[0].ecn_on());
    CHECK(!h.c[1].ecn_on());
    CHECK_EQ(ecn_flags(h.sent[1].front().seg), 0u);
    CHECK_EQ(ecn_flags(h.sent[0].front().seg), a == ecn_request ? ece_cwr : 0u);
  }
  // A SYN-ACK with both ECE and CWR is no ECN-setup SYN-ACK.
  harness h(ecn_config(ecn_request), ecn_config(ecn_accept));
  h.c[0].open_active({1000}, h.now, 0);
  auto syn = h.c[0].next_output(h.now);
  REQUIRE(syn.has_value());
  tcp::segment synack;
  synack.source_port = 80;
  synack.destination_port = 1000;
  synack.sequence = {5000};
  synack.acknowledgment = {1001};
  synack.flags = static_cast<std::uint8_t>(tcp::flag::syn | tcp::flag::ack | ece_cwr);
  synack.window = 8192;
  h.c[0].on_segment(synack, h.now);
  CHECK(h.c[0].current() == tcp::state::established);
  CHECK(!h.c[0].ecn_on());
}

TEST_CASE("tcp: an ECN-setup SYN that timed out goes again without ECE and CWR "
          "(RFC 3168 6.1.1.1)") {
  harness h(ecn_config(ecn_request), ecn_config(ecn_accept));
  h.c[0].open_active({1000}, h.now, 0);
  auto first = h.c[0].next_output(h.now);
  REQUIRE(first.has_value());
  CHECK_EQ(ecn_flags(first->seg), ece_cwr);
  h.now = h.c[0].next_deadline();
  h.c[0].on_timer(h.now);
  auto again = h.c[0].next_output(h.now);
  REQUIRE(again.has_value());
  CHECK(again->seg.has(tcp::flag::syn));
  CHECK_EQ(ecn_flags(again->seg), 0u);
}

TEST_CASE("tcp: new data is ECT(0); retransmissions, ACKs and SYNs are not (RFC 3168 6.1)") {
  harness h(ecn_config(ecn_request), ecn_config(ecn_accept));
  h.connect();
  h.w.drop_nth = 3;
  auto d = pattern(20000, 7);
  std::vector<std::byte> g;
  REQUIRE(transfer(h, 0, d, g));
  CHECK(g == d);
  REQUIRE(h.c[0].stats().retransmissions > 0u);
  tcp::seq high{1001};
  unsigned ect = 0, plain_retransmissions = 0;
  for (const auto& o : h.sent[0]) {
    if (o.seg.has(tcp::flag::syn) || o.payload_length == 0) {
      CHECK_EQ(o.seg.ecn, tcp::ecn::not_ect);
      continue;
    }
    const tcp::seq end = o.seg.sequence + static_cast<std::uint32_t>(o.payload_length);
    if (o.seg.sequence < high) {
      CHECK_EQ(o.seg.ecn, tcp::ecn::not_ect);
      ++plain_retransmissions;
    } else {
      CHECK_EQ(o.seg.ecn, tcp::ecn::ect0);
      ++ect;
    }
    if (high < end)
      high = end;
  }
  CHECK(ect >= 20u);
  CHECK(plain_retransmissions >= 1u);
  for (const auto& o : h.sent[1])
    CHECK_EQ(o.seg.ecn, tcp::ecn::not_ect);
}

TEST_CASE("tcp: a CE mark is echoed until CWR, and the sender halves its window once a "
          "window (RFC 3168 6.1.2, 6.1.3)") {
  // Two marks in one window cut once; a mark a window later cuts again.
  for (int late = 0; late < 2; ++late) {
    harness h(ecn_config(ecn_request), ecn_config(ecn_accept), 8192, 65535, 65535);
    h.connect();
    h.w.ce_set = {5, late ? 60u : 6u};
    auto d = pattern(120000, 8);
    std::vector<std::byte> g;
    REQUIRE(transfer(h, 0, d, g));
    CHECK(g == d);
    h.flush(1);
    CHECK_EQ(h.c[1].stats().ecn_ce_received, 2u);
    CHECK_EQ(h.c[0].stats().ecn_reductions, late ? 2u : 1u);
    CHECK_EQ(h.c[0].stats().fast_retransmits, 0u);
    CHECK_EQ(h.c[0].stats().timeouts, 0u);
    // One CWR a cut, and the receiver stops echoing once it has it.
    unsigned cwr = 0, ece = 0;
    for (const auto& o : h.sent[0])
      cwr += o.seg.has(tcp::flag::cwr) && !o.seg.has(tcp::flag::syn);
    for (const auto& o : h.sent[1])
      ece += o.seg.has(tcp::flag::ece) && !o.seg.has(tcp::flag::syn);
    CHECK_EQ(cwr, late ? 2u : 1u);
    CHECK(ece >= 1u);
    CHECK(!h.last[1].has(tcp::flag::ece));
  }
}

#if !VTR_TCP_CUBIC // Reno's halving; CUBIC's cut by beta is a case of its own
TEST_CASE("tcp: an ECE on the first ACK after the mark halves the congestion window") {
  // ISNs low and in the upper half of the sequence space (modular comparisons).
  for (const std::uint32_t iss : {1000u, 0x90000000u}) {
    harness h(ecn_config(ecn_request), ecn_config(ecn_accept), 8192, 65535, 65535);
    h.connect(iss, 0xc0000000u);
    h.c[0].write(pattern(8000, 9));
    h.flush(0); // eight segments, cwnd ten
    const std::uint32_t before = h.c[0].cwnd();
    tcp::segment ack;
    ack.source_port = 80;
    ack.destination_port = 1000;
    ack.sequence = {0xc0000001u};
    ack.acknowledgment = {iss + 1001};
    ack.flags = tcp::flag::ack | tcp::flag::ece;
    ack.window = h.last[1].window;
    h.c[0].on_segment(ack, h.now);
    CHECK_EQ(h.c[0].cwnd(), std::max<std::uint32_t>(8000 / 2, 2000)); // FlightSize / 2
    CHECK(h.c[0].cwnd() < before);
    // Another ECE in the same window changes nothing, and grows nothing.
    ack.acknowledgment = {iss + 2001};
    h.c[0].on_segment(ack, h.now);
    CHECK_EQ(h.c[0].cwnd(), 4000u);
    CHECK_EQ(h.c[0].stats().ecn_reductions, 1u);
  }
  // The passive side as the sender, its ISS in the upper half.
  {
    harness h(ecn_config(ecn_request), ecn_config(ecn_accept), 65535, 8192, 65535);
    h.connect(1000, 0xc0000000u);
    REQUIRE(h.c[1].ecn_on());
    h.c[1].write(pattern(8000, 9));
    h.flush(1);
    tcp::segment ack;
    ack.source_port = 1000;
    ack.destination_port = 80;
    ack.sequence = {1001};
    ack.acknowledgment = {0xc0000001u + 1000};
    ack.flags = tcp::flag::ack | tcp::flag::ece;
    ack.window = h.last[0].window;
    h.c[1].on_segment(ack, h.now);
    CHECK_EQ(h.c[1].stats().ecn_reductions, 1u);
  }
  // After a timeout, an echo of a mark from before it is answered by that cut already.
  harness h(ecn_config(ecn_request), ecn_config(ecn_accept), 8192, 65535, 65535);
  h.connect();
  h.c[0].write(pattern(5000, 9));
  h.flush(0);
  h.w.on_way.clear();
  h.now = h.c[0].next_deadline();
  h.c[0].on_timer(h.now);
  REQUIRE(h.c[0].stats().timeouts == 1u);
  tcp::segment ack;
  ack.source_port = 80;
  ack.destination_port = 1000;
  ack.sequence = {5001};
  ack.acknowledgment = {2001};
  ack.flags = tcp::flag::ack | tcp::flag::ece;
  ack.window = h.last[1].window;
  h.c[0].on_segment(ack, h.now);
  CHECK_EQ(h.c[0].stats().ecn_reductions, 0u);
}
#endif

TEST_CASE("tcp: a SYN with ECE but not CWR is no ECN-setup SYN (RFC 3168 6.1.1)") {
  harness h(ecn_config(ecn_request), ecn_config(ecn_accept));
  h.c[0].open_active({1000}, h.now, 0);
  auto syn = h.c[0].next_output(h.now);
  REQUIRE(syn.has_value());
  syn->seg.flags = static_cast<std::uint8_t>(syn->seg.flags & ~tcp::flag::cwr);
  h.c[1].open_passive(syn->seg, {5000}, h.now, 0);
  CHECK(!h.c[1].ecn_on());
  auto synack = h.c[1].next_output(h.now);
  REQUIRE(synack.has_value());
  CHECK_EQ(ecn_flags(synack->seg), 0u);
}

TEST_CASE("tcp: data resent after a timeout is not ECN-capable (RFC 3168 6.1.5)") {
  harness h(ecn_config(ecn_request), ecn_config(ecn_accept));
  h.connect();
  h.w.drop_set = {3}; // the last segment: no duplicate ACKs, a timeout resends it
  auto d = pattern(3000, 10);
  std::vector<std::byte> g;
  REQUIRE(transfer(h, 0, d, g));
  CHECK(g == d);
  REQUIRE(h.c[0].stats().timeouts >= 1u);
  unsigned resent = 0;
  for (const auto& o : h.sent[0])
    if (o.seg.sequence == tcp::seq{3001} && o.payload_length > 0)
      CHECK_EQ(o.seg.ecn, ++resent == 1 ? tcp::ecn::ect0 : tcp::ecn::not_ect);
  CHECK(resent >= 2u);
}
#endif

// --- congestion control and recovery (RFC 5681, RFC 6582) --------------------------------

TEST_CASE("tcp: congestion window rules of RFC 5681") {
  {
    harness h; // the ACK of the SYN-ACK does not grow cwnd (3.1)
    h.connect();
    CHECK_EQ(h.c[0].cwnd(), 10000u);
    CHECK_EQ(h.c[1].cwnd(), 10000u);
  }
  {
    harness h; // a lost SYN leaves an initial window of one segment (3.1)
    h.c[0].open_active({1000}, h.now, 0);
    h.flush(0);
    h.w.on_way.clear();
    h.now = h.c[0].next_deadline();
    h.c[0].on_timer(h.now);
    h.flush(0);
    packet p = std::move(h.w.on_way.front());
    h.w.on_way.pop_front();
    h.now = p.at;
    auto syn = tcp::parse(p.bytes, A, B, true);
    REQUIRE(syn.has_value());
    h.c[1].open_passive(*syn, {5000}, h.now, 0);
    REQUIRE(h.run_until([&] { return h.c[0].current() == tcp::state::established; }));
    CHECK_EQ(h.c[0].cwnd(), 1000u);
  }
  {
    // Restart after idle: cwnd falls back to the initial window (4.1). The receiver's
    // window is large enough for cwnd to grow past the initial window first.
    harness h(test_config(), test_config(), 8192, 32768, 32768);
    h.connect();
    const auto data = pattern(30000, 2);
    h.c[0].write(data);
    REQUIRE(h.run_until([&] {
      std::byte sink[4096];
      while (h.c[1].read(sink) > 0) {
      }
      return h.c[0].unsent_or_unacked() == 0;
    }));
    CHECK(h.c[0].cwnd() > 10000u);
    h.now = h.now + seconds(5);
    h.c[0].write(std::span(data).first(100));
    REQUIRE(h.c[0].next_output(h.now).has_value());
    CHECK_EQ(h.c[0].cwnd(), 10000u);
  }
  {
    // Limited transmit (3.2, RFC 3042): with a 2-segment window and the first segment
    // lost, the first two duplicate ACKs each release a new segment, so a third duplicate
    // ACK arrives and fast retransmit repairs the loss without a timeout.
    tcp::config cfg = test_config();
    cfg.initial_window = 2;
    harness h(cfg, cfg);
    h.connect();
    h.w.drop_nth = 1;
    const auto data = pattern(4000, 3);
    h.c[0].write(data);
    REQUIRE(h.run_until([&] { return h.c[0].unsent_or_unacked() == 0; }));
    CHECK_EQ(h.c[0].stats().fast_retransmits, 1u);
    CHECK_EQ(h.c[0].stats().timeouts, 0u);
  }
}

TEST_CASE("tcp: cwnd stops growing at the peer's largest window") {
  // A long bulk transfer to a 32 KiB receiver: every ACK used to add to cwnd.
  harness h(test_config(), test_config(), 8192, 32768, 32768);
  h.connect();
  const auto d = pattern(2000000, 11);
  std::vector<std::byte> g;
  REQUIRE(transfer(h, 0, d, g));
  CHECK(g == d);
  CHECK(h.c[0].cwnd() <= 32768u);
}

TEST_CASE("tcp: with a burst, data goes as multi-segment outputs within the windows") {
  for (const double loss : {0.0, 0.02}) {
    harness h(test_config(), test_config(), 8192, 65536, 65536);
    h.w.loss = loss;
    h.burst[0] = 16000;
    h.connect();
    // The first flight: the initial window (10 segments of 1000), as one output, cut into
    // the same ten segments a sender without a burst sends.
    const auto first = pattern(30000, 3);
    REQUIRE(h.c[0].write(first) == first.size());
    const std::size_t before = h.sent[0].size();
    h.flush(0);
    if (loss == 0.0) {
      CHECK_EQ(h.bursts[0], 1u);
      CHECK_EQ(h.largest_output[0], 10000u);
      CHECK_EQ(h.burst_segment_size[0], 1000u);
      CHECK_EQ(h.sent[0].size() - before, 10u);
      for (std::size_t i = before; i < h.sent[0].size(); ++i) {
        CHECK_EQ(h.sent[0][i].payload_length, 1000u);
        CHECK(!(h.sent[0][i].seg.flags & tcp::flag::psh) || i + 1 == h.sent[0].size());
      }
    }
    // A bulk transfer: every byte arrives in order; no output past the burst, and every
    // multi-segment output a whole number of segments unless it ends the data.
    std::vector<std::byte> g;
    REQUIRE(h.run_until([&] {
      std::byte sink[4096];
      while (std::size_t n = h.c[1].read(sink))
        g.insert(g.end(), sink, sink + n);
      return g.size() == first.size();
    }));
    CHECK(g == first);
    g.clear();
    const auto d = pattern(400000, 4);
    REQUIRE(transfer(h, 0, d, g));
    CHECK(g == d);
    CHECK(h.bursts[0] > 10u);
    CHECK(h.largest_output[0] <= 16000u);
    CHECK(h.largest_output[0] > 1000u);
    CHECK_EQ(h.ragged_bursts[0], 0u);
    if (loss > 0)
      CHECK(h.c[0].stats().retransmissions > 0u);
  }
}

TEST_CASE("tcp: bursts are whole segments when the burst or the window is not") {
  // A burst of 16.5 segments, and a peer window (65,536) that is no multiple of 1000:
  // outputs still end on a segment boundary unless they end the data.
  for (const std::uint32_t b : {16500u, 64000u}) {
    harness h(test_config(), test_config(), 8192, 65536, 65536);
    h.burst[0] = b;
    h.connect();
    const auto d = pattern(600000, 8);
    std::vector<std::byte> g;
    REQUIRE(transfer(h, 0, d, g));
    CHECK(g == d);
    CHECK(h.bursts[0] > 0u);
    CHECK_EQ(h.ragged_bursts[0], 0u);
    CHECK(h.largest_output[0] <= b / 1000 * 1000);
  }
}

TEST_CASE("tcp: a burst limited by a peer window of no whole segments ends on a segment") {
  // cwnd (40 segments) above the peer's 20,500-byte window: the first output is 20 whole
  // segments, and the 500 left in the window wait (Nagle), as single segments would.
  tcp::config cfg = test_config();
  cfg.initial_window = 40;
  harness h(cfg, test_config(), 8192, 20500, 65536);
  h.burst[0] = 64000;
  h.connect();
  const auto d = pattern(60000, 11);
  REQUIRE(h.c[0].write(d) == d.size());
  h.flush(0);
  CHECK_EQ(h.largest_output[0], 20000u);
  CHECK_EQ(h.ragged_bursts[0], 0u);
  std::vector<std::byte> g;
  REQUIRE(h.run_until([&] {
    std::byte sink[4096];
    while (std::size_t n = h.c[1].read(sink))
      g.insert(g.end(), sink, sink + n);
    return g.size() == d.size();
  }));
  CHECK(g == d);
  CHECK_EQ(h.ragged_bursts[0], 0u);
}

TEST_CASE("tcp: urgent data is never part of a burst") {
  harness h(test_config(), test_config(), 8192, 65536, 65536);
  h.burst[0] = 16000;
  h.connect();
  const auto d = pattern(8000, 9);
  REQUIRE(h.c[0].write(d) == d.size());
  h.c[0].mark_urgent();
  h.flush(0);
  CHECK_EQ(h.flagged_bursts[0], 0u);
  CHECK_EQ(h.bursts[0], 0u);
  CHECK(h.sent[0].back().seg.has(tcp::flag::urg));
  std::vector<std::byte> g;
  REQUIRE(h.run_until([&] {
    std::byte sink[4096];
    while (std::size_t n = h.c[1].read(sink))
      g.insert(g.end(), sink, sink + n);
    return g.size() == d.size();
  }));
  CHECK(g == d);
}

TEST_CASE("tcp: without a burst, or with one under a segment, outputs stay single segments") {
  for (const std::uint32_t b : {0u, 999u, 1000u}) {
    harness h(test_config(), test_config(), 8192, 65536, 65536);
    h.burst[0] = b;
    h.connect();
    const auto d = pattern(100000, 5);
    std::vector<std::byte> g;
    REQUIRE(transfer(h, 0, d, g));
    CHECK(g == d);
    CHECK_EQ(h.bursts[0], 0u);
    CHECK_EQ(h.largest_output[0], 1000u);
  }
}

TEST_CASE("tcp: a burst cut short by the window leaves the tail to Nagle as one segment would") {
  // 25,500 bytes written with 10,000 of window: two outputs of whole segments would be
  // wrong past the window; the first is exactly the window, and the 500-byte tail waits
  // for the ACKs (Nagle) as without a burst.
  harness h(test_config(), test_config(), 8192, 65536, 65536);
  h.burst[0] = 64000;
  h.connect();
  const auto d = pattern(25500, 6);
  REQUIRE(h.c[0].write(d) == d.size());
  h.flush(0);
  CHECK_EQ(h.largest_output[0], 10000u);
  CHECK_EQ(h.c[0].unsent_or_unacked(), 25500u);
  std::vector<std::byte> g;
  REQUIRE(h.run_until([&] {
    std::byte sink[4096];
    while (std::size_t n = h.c[1].read(sink))
      g.insert(g.end(), sink, sink + n);
    return g.size() == d.size();
  }));
  CHECK(g == d);
  for (auto& o : h.sent[0])
    CHECK(o.payload_length <= 1000u); // the device's pieces
}

#if VTR_TCP_ECN
TEST_CASE("tcp: the segment carrying CWR is never part of a burst") {
  tcp::config cfg = test_config();
  cfg.ecn = tcp::config::ecn_use::request;
  harness h(cfg, cfg, 8192, 65536, 65536);
  h.burst[0] = 16000;
  h.w.ce_set = {5};
  h.connect();
  // Ten segments, the fifth marked CE: the window is cut, and the CWR waits for new data,
  // which comes once all is acknowledged (nothing in flight: room for a burst).
  const auto a = pattern(10000, 7);
  std::vector<std::byte> g;
  REQUIRE(transfer(h, 0, a, g));
  REQUIRE(h.run_until([&] { return h.c[0].unsent_or_unacked() == 0; }));
  CHECK(h.c[0].stats().ecn_reductions > 0u);
  const std::size_t before = h.sent[0].size();
  const auto d = pattern(20000, 10);
  REQUIRE(h.c[0].write(d) == d.size());
  h.flush(0);
  REQUIRE(h.sent[0].size() > before);
  CHECK(h.sent[0][before].seg.has(tcp::flag::cwr));
  g.clear();
  REQUIRE(h.run_until([&] {
    std::byte sink[4096];
    while (std::size_t n = h.c[1].read(sink))
      g.insert(g.end(), sink, sink + n);
    return g.size() == d.size();
  }));
  CHECK(g == d);
  unsigned cwr = 0;
  for (auto& o : h.sent[0])
    cwr += o.seg.has(tcp::flag::cwr) && !o.seg.has(tcp::flag::syn);
  CHECK_EQ(cwr, 1u);
  CHECK_EQ(h.flagged_bursts[0], 0u); // it went alone
  CHECK(h.bursts[0] > 0u);           // others did not
}
#endif

#if VTR_TCP_SACK
TEST_CASE("tcp: a D-SACK is never part of a burst: one segment reports the duplicate (RFC "
          "2883 4)") {
  // The device copies a burst's header to every segment it cuts: a D-SACK owed when the
  // receiver next sends a burst would report one duplicate on each of them (P9T-4).
  harness h;
  h.burst[1] = 8000;
  h.connect();
  const auto d = pattern(1000, 1);
  h.c[0].write(d);
  std::byte buf[2000];
  REQUIRE(h.run_until([&] { return h.c[1].read(buf) > 0; }));
  REQUIRE(h.run_until([&] { return h.c[0].unsent_or_unacked() == 0; }));
  tcp::segment dup{};
  for (auto& o : h.sent[0])
    if (o.payload_length == 1000)
      dup = o.seg;
  dup.source_port = 1000;
  dup.destination_port = 80;
  dup.payload = std::span<const std::byte>(d);
  h.c[1].on_segment(dup, h.now); // the same segment again (a spurious retransmission)
  const std::size_t from = h.sent[1].size();
  const auto reply = pattern(8000, 2);
  REQUIRE(h.c[1].write(reply) == reply.size());
  h.flush(1);
  unsigned with_dsack = 0, total = 0;
  for (std::size_t i = from; i < h.sent[1].size(); ++i) {
    const auto& s = h.sent[1][i].seg;
    ++total;
    with_dsack += s.sack_count > 0 && s.sack[0].end <= s.acknowledgment;
  }
  CHECK_EQ(total, 9u);
  CHECK_EQ(with_dsack, 1u);
  CHECK(h.sent[1][from].seg.sack_count > 0); // the first, alone
  CHECK_EQ(h.sent[1][from].payload_length, size_t{h.c[1].peer_mss()} - 12u);
  CHECK(h.bursts[1] > 0u); // the rest went as a burst
}
#endif

#if VTR_TCP_RACK
TEST_CASE("tcp: RACK sees a loss inside a burst from the segments SACKed after it (RFC 8985 "
          "6.2)") {
  // The device cuts a burst into segments sent at one time: those SACKed above a hole
  // in it are transmissions sent after the hole (RFC 8985 orders equal times by sequence),
  // so RACK finds the hole after an RTT without waiting for three duplicates or the RTO
  // (P9T-3). The same drops with and without bursts repair the same way.
  struct run_case {
    std::size_t size;
    std::uint32_t drop; // the data segment lost, 1-based
  };
  for (const run_case rc : {run_case{5000, 4}, run_case{5000, 3}, run_case{60000, 9}}) {
    std::uint64_t retx[2]{}, timeouts[2]{}, rack[2]{};
    for (int b = 0; b < 2; ++b) {
      harness h(rack_config(), rack_config(), 65536, 65536, 65536);
      h.burst[0] = b ? 8000 : 0;
      h.connect();
      h.w.drop_set = {rc.drop};
      const auto d = pattern(rc.size, 5);
      std::vector<std::byte> g;
      REQUIRE(transfer(h, 0, d, g));
      CHECK(g == d);
      if (b)
        CHECK(h.bursts[0] > 0u);
      retx[b] = h.c[0].stats().retransmissions;
      timeouts[b] = h.c[0].stats().timeouts;
      rack[b] = h.c[0].stats().rack_recoveries;
    }
    CHECK_EQ(timeouts[1], 0u);
    CHECK_EQ(retx[1], 1u);
    CHECK_EQ(rack[1], rack[0]);
    CHECK_EQ(retx[1], retx[0]);
  }
}
#endif

TEST_CASE("tcp: an application-limited sender does not grow cwnd") {
  // One small write per round trip uses a tenth of the initial window: cwnd stays put.
  harness h;
  h.connect();
  const auto d = pattern(500, 12);
  for (int i = 0; i < 200; ++i) {
    REQUIRE(h.c[0].write(d) == d.size());
    REQUIRE(h.run_until([&] {
      std::byte sink[1024];
      while (h.c[1].read(sink) > 0) {
      }
      return h.c[0].unsent_or_unacked() == 0;
    }));
  }
  CHECK_EQ(h.c[0].cwnd(), 10000u);
}

TEST_CASE("tcp: reno growth and recovery inflation stop at the cap and never wrap") {
  tcp::reno r;
  r.init(1460, 10);
  for (std::uint32_t i = 0; i < 3000000; ++i) // more ACKs than it took to wrap a uint32
    r.on_ack(1460, 1460, 1u << 30);
  CHECK_EQ(r.window(), 1u << 30);
  r.on_triple_dup_ack(1u << 30, 1460);
  for (std::uint32_t i = 0; i < 3000000; ++i)
    r.on_dup_ack_in_recovery(1460, 1u << 30);
  CHECK_EQ(r.window(), 1u << 30);
  // A window already above the cap (the peer's window shrank) is not cut by growth.
  r.on_ack(1460, 1460, 1000);
  CHECK_EQ(r.window(), 1u << 30);
}

#if !VTR_TCP_CUBIC // Reno's window arithmetic (RFC 5681, 6582); CUBIC has its own cases
TEST_CASE("tcp: a partial ACK deflates cwnd and retransmits the next hole (RFC 6582 3.2)") {
  harness h(test_config(), test_config(), 8192, 32768, 32768);
  h.connect();
  const auto d = pattern(10000, 13);
  REQUIRE(h.c[0].write(d) == d.size());
  std::vector<tcp::outgoing> segs;
  while (auto o = h.c[0].next_output(h.now))
    segs.push_back(*o);
  REQUIRE(segs.size() == 10u); // the initial window; segments 0 and 4 are lost
  const std::uint16_t wnd = h.last[1].window;
  const tcp::seq first = segs[0].seg.sequence;
  for (int i = 0; i < 3; ++i)
    peer_ack(h, first, wnd);
  REQUIRE(h.c[0].stats().fast_retransmits == 1u);
  auto rtx = h.c[0].next_output(h.now);
  REQUIRE(rtx.has_value());
  CHECK(rtx->seg.sequence == first);
  for (int i = 0; i < 5; ++i) // segments 5 to 9 arrive after 1 to 3: dup ACKs inflate
    peer_ack(h, first, wnd);
  while (h.c[0].next_output(h.now)) {
  }
  const std::uint32_t before = h.c[0].cwnd();
  CHECK_EQ(before, 5000u + 3000u + 5000u); // ssthresh + 3 SMSS + one SMSS per dup ACK
  // The retransmission fills hole 0: the ACK covers segments 0 to 3 (4000 bytes) and
  // stops at the second hole, below `recover`.
  peer_ack(h, segs[4].seg.sequence, wnd);
  CHECK_EQ(h.c[0].cwnd(), before - 4000u + 1000u);
  auto next = h.c[0].next_output(h.now);
  REQUIRE(next.has_value());
  CHECK(next->seg.sequence == segs[4].seg.sequence);
  CHECK(next->payload_length > 0u);
}

TEST_CASE("tcp: a full ACK ends recovery with cwnd at ssthresh (RFC 6582 3.2)") {
  harness h(test_config(), test_config(), 8192, 32768, 32768);
  h.connect();
  const auto d = pattern(10000, 13);
  REQUIRE(h.c[0].write(d) == d.size());
  std::vector<tcp::outgoing> segs;
  while (auto o = h.c[0].next_output(h.now))
    segs.push_back(*o);
  REQUIRE(segs.size() == 10u); // segment 0 is lost
  const std::uint16_t wnd = h.last[1].window;
  const tcp::seq first = segs[0].seg.sequence;
  for (int i = 0; i < 8; ++i) // three start recovery, five more inflate cwnd
    peer_ack(h, first, wnd);
  REQUIRE(h.c[0].stats().fast_retransmits == 1u);
  while (h.c[0].next_output(h.now)) {
  }
  REQUIRE(h.c[0].cwnd() > 5000u);   // inflated
  peer_ack(h, first + 10000u, wnd); // the retransmission fills the only hole: all acked
  CHECK_EQ(h.c[0].cwnd(), 5000u);   // ssthresh: half the flight at the third dup ACK
}

TEST_CASE("tcp: a loss in the next window reduces cwnd again (RFC 5681 4.3)") {
  harness h(test_config(), test_config(), 8192, 32768, 32768);
  h.connect();
  const auto d = pattern(15000, 19);
  REQUIRE(h.c[0].write(d) == d.size());
  std::vector<tcp::outgoing> segs;
  while (auto o = h.c[0].next_output(h.now))
    segs.push_back(*o);
  REQUIRE(segs.size() == 10u);
  const std::uint16_t wnd = h.last[1].window;
  const tcp::seq first = segs[0].seg.sequence;
  for (int i = 0; i < 3; ++i) { // first loss: recovery, then a full ACK ends it at 5000
    peer_ack(h, first, wnd);
    while (h.c[0].next_output(h.now)) {
    }
  }
  peer_ack(h, first + 12000u, wnd); // 10 segments and limited transmit's 2
  REQUIRE(h.c[0].cwnd() == 5000u);
  segs.clear();
  while (auto o = h.c[0].next_output(h.now))
    segs.push_back(*o);
  REQUIRE(segs.size() == 3u); // the rest: 3000 bytes, a smaller flight
  for (int i = 0; i < 3; ++i) // the next window loses its first segment
    peer_ack(h, first + 12000u, wnd);
  CHECK_EQ(h.c[0].stats().fast_retransmits, 2u);
  CHECK_EQ(h.c[0].cwnd(), 2000u + 3000u); // max(3000 / 2, 2 SMSS) + 3 SMSS
}

#endif

TEST_CASE("tcp: the RTO timer starts with data, restarts on new ACKs, stops (RFC 6298 5.1-5.3)") {
  harness h(test_config(), test_config(), 8192, 32768, 32768);
  h.connect();
  REQUIRE(h.c[0].next_deadline() == instant::max()); // nothing outstanding: no timer
  const auto d = pattern(2000, 5);
  REQUIRE(h.c[0].write(d) == d.size());
  std::vector<tcp::outgoing> segs;
  while (auto o = h.c[0].next_output(h.now))
    segs.push_back(*o);
  REQUIRE(segs.size() == 2u);
  const duration rto = h.c[0].stats().rto;
  CHECK(h.c[0].next_deadline() == h.now + rto); // 5.1: started with the first data
  const std::uint16_t wnd = h.last[1].window;
  h.now = h.now + duration{rto.ns / 2};
  peer_ack(h, segs[1].seg.sequence, wnd); // acknowledges the first segment only
  CHECK(h.c[0].next_deadline() == h.now + h.c[0].stats().rto); // 5.3: restarted
  h.now = h.now + duration{rto.ns / 4};
  peer_ack(h, segs[1].seg.sequence + 1000u, wnd);
  CHECK(h.c[0].next_deadline() == instant::max()); // 5.2: stopped
  CHECK_EQ(h.c[0].stats().timeouts, 0u);
}

#if !VTR_TCP_CUBIC // Reno's window arithmetic again
TEST_CASE("tcp: an RTO sets cwnd to one segment, in fast recovery too (RFC 5681 3.1, 3.2)") {
  harness h(test_config(), test_config(), 8192, 32768, 32768);
  h.connect();
  const auto d = pattern(10000, 17);
  REQUIRE(h.c[0].write(d) == d.size());
  std::vector<tcp::outgoing> segs;
  while (auto o = h.c[0].next_output(h.now))
    segs.push_back(*o);
  REQUIRE(segs.size() == 10u); // segment 0 is lost, and so is its fast retransmission
  const std::uint16_t wnd = h.last[1].window;
  for (int i = 0; i < 3; ++i)
    peer_ack(h, segs[0].seg.sequence, wnd);
  REQUIRE(h.c[0].stats().fast_retransmits == 1u);
  while (h.c[0].next_output(h.now)) {
  }
  REQUIRE(h.c[0].cwnd() == 8000u); // ssthresh 5000 + 3 SMSS
  h.now = h.c[0].next_deadline();
  h.c[0].on_timer(h.now);
  CHECK_EQ(h.c[0].stats().timeouts, 1u);
  CHECK_EQ(h.c[0].cwnd(), 1000u); // the loss window: reduced a second time
  auto rtx = h.c[0].next_output(h.now);
  REQUIRE(rtx.has_value());
  CHECK(rtx->seg.sequence == segs[0].seg.sequence);
  CHECK(!h.c[0].next_output(h.now).has_value()); // one segment, not the window
}

TEST_CASE("tcp: fast recovery sends new data once inflation opens the window (RFC 5681 3.2)") {
  harness h(test_config(), test_config(), 8192, 32768, 32768);
  h.connect();
  const auto d = pattern(20000, 18);
  REQUIRE(h.c[0].write(d) == d.size());
  std::vector<tcp::outgoing> segs;
  while (auto o = h.c[0].next_output(h.now))
    segs.push_back(*o);
  REQUIRE(segs.size() == 10u); // segment 0 is lost
  const std::uint16_t wnd = h.last[1].window;
  const tcp::seq first = segs[0].seg.sequence;
  tcp::seq highest = segs[9].seg.sequence + 1000u;
  auto drain = [&] {
    std::uint32_t fresh = 0;
    while (auto o = h.c[0].next_output(h.now))
      if (o->payload_length > 0 && o->seg.sequence == highest) {
        highest = highest + static_cast<std::uint32_t>(o->payload_length);
        ++fresh;
      }
    return fresh;
  };
  for (int i = 0; i < 3; ++i) { // limited transmit sends two, then fast retransmit
    peer_ack(h, first, wnd);
    drain();
  }
  REQUIRE(h.c[0].stats().fast_retransmits == 1u);
  // cwnd 8000 with 12000 in flight: the next four duplicate ACKs only inflate it.
  std::uint32_t fresh = 0;
  for (int i = 0; i < 4; ++i) {
    peer_ack(h, first, wnd);
    fresh += drain();
  }
  CHECK_EQ(fresh, 0u);
  for (int i = 0; i < 3; ++i) { // 13000 to 15000: one new segment each
    peer_ack(h, first, wnd);
    fresh += drain();
  }
  CHECK_EQ(fresh, 3u);
  CHECK_EQ(h.c[0].stats().timeouts, 0u);
}

#endif

namespace {
// An ACK clock for a congestion controller in congestion avoidance: each RTT, a window's
// worth of one-segment ACKs, spread evenly over it, until `until`.
void ack_clock(tcp::cubic& c, instant& now, duration rtt, instant until, std::uint32_t mss) {
  while (now < until) {
    const std::uint32_t acks = std::max(1u, c.window() / mss);
    for (std::uint32_t i = 0; i < acks; ++i) {
      now = now + rtt / acks;
      c.on_ack(mss, mss, 1u << 30, now, rtt);
    }
  }
}
// Slow start from ten segments to `segments`.
void slow_start_to(tcp::cubic& c, std::uint32_t segments, std::uint32_t mss) {
  c.init(mss, 10);
  while (c.window() < segments * mss)
    c.on_ack(mss, mss, 1u << 30, instant{}, milliseconds(100));
}
long double in_seconds(duration d) { return static_cast<long double>(d.ns) / 1e9L; }
// RFC 9438's W_cubic(t) in segments, t seconds after the epoch began.
long double w_cubic_ref(long double t, long double w_max, long double cwnd_epoch) {
  const long double k = std::cbrt((w_max - cwnd_epoch) / 0.4L);
  return 0.4L * (t - k) * (t - k) * (t - k) + w_max;
}
} // namespace

TEST_CASE("tcp: CUBIC: after a loss the window follows W_cubic, back at W_max after K, then "
          "beyond (RFC 9438 4.2)") {
  constexpr std::uint32_t mss = 1000;
  tcp::cubic c;
  slow_start_to(c, 100, mss);
  CHECK_EQ(c.window(), 100 * mss);
  c.on_triple_dup_ack(100 * mss, mss);
  CHECK_EQ(c.w_max(), 100 * mss);
  CHECK_EQ(c.ssthresh(), 70 * mss); // beta 0.7
  c.on_recovery_exit();
  CHECK_EQ(c.window(), 70 * mss);
  instant now{};
  const instant epoch = now;
  const duration rtt = milliseconds(100);
  // K = cbrt(30 / 0.4) = 4.217 s: concave up to it, convex after.
  for (const int ms : {1000, 2000, 4217, 6000, 8000, 10000}) {
    ack_clock(c, now, rtt, epoch + milliseconds(ms), mss);
    const long double ref = w_cubic_ref(in_seconds(now - epoch), 100, 70) * mss;
    CHECK(std::fabs(static_cast<long double>(c.window()) - ref) <= ref * 0.03L);
  }
}

TEST_CASE("tcp: CUBIC: an ACK grows the window by (target - cwnd) / cwnd an SMSS, the "
          "target at most 1.5 cwnd, the remainder carried (RFC 9438 4.4, 4.5)") {
  constexpr std::uint32_t mss = 1000;
  tcp::cubic c;
  slow_start_to(c, 100, mss);
  c.on_triple_dup_ack(100 * mss, mss);
  c.on_recovery_exit(); // 70 segments
  // The epoch's first ACK, at t = 0: W_cubic(0) is the window (70004 bytes, rounded),
  // below W_est (70007: 9/17 of an SMSS spread over 70 segments), so the Reno-friendly
  // region decides (4.3 compares W_cubic(t), not the target W_cubic(t + RTT), with W_est).
  c.on_ack(mss, mss, 1u << 30, instant{}, seconds(10));
  CHECK_EQ(c.window(), 70007u);
  // At t = 1 s W_cubic leads (86.7 segments); an RTT of 10 s puts W_cubic(t + RTT) at 178
  // segments: the target stops at 1.5 cwnd, 35003 bytes up.
  const instant t1 = instant{} + seconds(1);
  c.on_ack(mss, mss, 1u << 30, t1, seconds(10));
  CHECK_EQ(c.window(), 70007u + 35003u * 1000u / 70007u); // + 499, 69507 carried
  // One byte acknowledged is 35253 / 70506 of a byte, on top of the remainder: the first
  // makes one, the second (34254 + 35253 < 70507) none, the third one again.
  c.on_ack(1, mss, 1u << 30, t1, seconds(10));
  CHECK_EQ(c.window(), 70507u);
  c.on_ack(1, mss, 1u << 30, t1, seconds(10));
  CHECK_EQ(c.window(), 70507u);
  c.on_ack(1, mss, 1u << 30, t1, seconds(10));
  CHECK_EQ(c.window(), 70508u);
}

TEST_CASE("tcp: CUBIC: a cut with the window above W_max starts a convex epoch from it "
          "(RFC 9438 4.2)") {
  // Idle took the window to 10 segments with 100 in flight; an ECN echo then sets W_max
  // to 10 and ssthresh to 70: the epoch grows from 70, not from W_max.
  constexpr std::uint32_t mss = 1000;
  tcp::cubic c;
  slow_start_to(c, 100, mss);
  c.on_idle(10 * mss);
  c.on_congestion_echo(100 * mss, mss);
  CHECK_EQ(c.w_max(), 10 * mss);
  CHECK_EQ(c.window(), 70 * mss);
  instant now{};
  const instant epoch = now;
  ack_clock(c, now, milliseconds(100), now + seconds(8), mss);
  const long double t = in_seconds(now - epoch);
  const long double ref = (0.4L * t * t * t + 70) * mss; // K = 0: 275 segments
  CHECK(std::fabs(static_cast<long double>(c.window()) - ref) <= ref * 0.05L);
}

TEST_CASE("tcp: CUBIC: a loss below the last W_max lowers it further (fast convergence, RFC "
          "9438 4.7); a timeout and an ECN echo cut by beta too (4.6, 4.8)") {
  constexpr std::uint32_t mss = 1000;
  tcp::cubic c;
  slow_start_to(c, 100, mss);
  c.on_triple_dup_ack(100 * mss, mss);
  c.on_recovery_exit();
  instant now{};
  ack_clock(c, now, milliseconds(100), now + milliseconds(1500), mss);
  const std::uint32_t w = c.window();
  CHECK(w < 100 * mss);
  c.on_triple_dup_ack(w, mss);
  CHECK_EQ(c.w_max(), static_cast<std::uint32_t>(std::uint64_t{w} * 17 / 20)); // (1 + beta) / 2
  CHECK_EQ(c.ssthresh(), static_cast<std::uint32_t>(std::uint64_t{w} * 7 / 10));
  // A new epoch, from the new W_max and window (at 2 s W_cubic still leads W_est).
  c.on_recovery_exit();
  const long double w_max = c.w_max() / 1000.0L, cwnd0 = c.window() / 1000.0L;
  const instant epoch = now;
  ack_clock(c, now, milliseconds(100), now + milliseconds(2000), mss);
  const long double ref = w_cubic_ref(in_seconds(now - epoch), w_max, cwnd0) * mss;
  CHECK(std::fabs(static_cast<long double>(c.window()) - ref) <= ref * 0.03L);

  tcp::cubic t;
  slow_start_to(t, 100, mss);
  t.on_timeout(100 * mss, mss);
  CHECK_EQ(t.window(), mss);
  CHECK_EQ(t.ssthresh(), 70 * mss);
  CHECK_EQ(t.w_max(), 100 * mss);
  tcp::cubic e;
  slow_start_to(e, 100, mss);
  e.on_congestion_echo(100 * mss, mss);
  CHECK_EQ(e.window(), 70 * mss);
  CHECK_EQ(e.w_max(), 100 * mss);
}

TEST_CASE("tcp: CUBIC: on a short RTT it grows as fast as Reno would (RFC 9438 4.3)") {
  // W_max 20 segments, RTT 1 ms: K is 2.5 s, a thousand RTTs, so the Reno-friendly
  // estimate leads: 0.53 segments an RTT up to W_max, one an RTT after it.
  constexpr std::uint32_t mss = 1000;
  tcp::cubic c;
  slow_start_to(c, 20, mss);
  c.on_triple_dup_ack(20 * mss, mss);
  c.on_recovery_exit();
  instant now{};
  ack_clock(c, now, milliseconds(1), now + milliseconds(1000), mss);
  CHECK(c.window() >= 900 * mss);
  CHECK(c.window() <= 1100 * mss);
}

TEST_CASE("tcp: CUBIC: a smaller MSS scales its windows; idle restarts the epoch") {
  constexpr std::uint32_t mss = 1000;
  tcp::cubic c;
  slow_start_to(c, 100, mss);
  c.on_triple_dup_ack(100 * mss, mss);
  c.on_recovery_exit();
  c.on_mss_decrease(mss, mss / 2);
  CHECK_EQ(c.window(), 35000u);
  CHECK_EQ(c.ssthresh(), 35000u);
  CHECK_EQ(c.w_max(), 50000u);
  // After idle the window restarts at ten segments and slow start runs to ssthresh; the
  // next epoch begins there, not where the old one would be by now.
  tcp::cubic d;
  slow_start_to(d, 100, mss);
  d.on_triple_dup_ack(100 * mss, mss);
  d.on_recovery_exit();
  instant now{};
  ack_clock(d, now, milliseconds(100), now + milliseconds(1000), mss);
  d.on_idle(10 * mss);
  CHECK_EQ(d.window(), 10 * mss);
  now = now + seconds(60);
  ack_clock(d, now, milliseconds(100), now + milliseconds(1000), mss);
  // Slow start (10 to 70 segments) takes three RTTs, then 0.7 s of a new epoch still
  // below W_max (100). The old epoch, 61 s on, would grow it by half an RTT.
  CHECK(d.window() > 75 * mss);
  CHECK(d.window() < 100 * mss);
}

#if VTR_TCP_CUBIC
TEST_CASE("tcp: CUBIC: a connection's window follows W_cubic in real time after a loss "
          "(RFC 9438 4.2)") {
  static_assert(std::is_same_v<tcp::connection::cc_type, tcp::cubic>);
  const tcp::config cfg = test_config();
  harness h(cfg, cfg, 8192, 1u << 20, 1u << 20);
  h.w.latency = milliseconds(50); // RTT 100 ms
  h.connect();
  h.w.drop_nth = 400; // in slow start, at a window of a few hundred segments
  const auto d = pattern(1 << 20, 3);
  std::size_t off = 0;
  std::byte buf[4096];
  auto step = [&] { // the sender always has data; the receiver reads everything
    off += h.c[0].write(std::span(d).subspan(off % d.size()));
    while (h.c[1].read(buf) > 0) {
    }
    return h.step();
  };
  // Until recovery ends: cwnd is then ssthresh.
  for (int i = 0;
       !(h.c[0].stats().fast_retransmits == 1 && h.c[0].cwnd() == h.c[0].congestion().ssthresh());
       ++i)
    REQUIRE(i < 1000000 && step());
  const instant epoch = h.now;
  const long double w_max = h.c[0].congestion().w_max() / 1000.0L;
  const long double cwnd0 = h.c[0].cwnd() / 1000.0L;
  REQUIRE(w_max > 100); // large enough that CUBIC and Reno part
  while (h.now < epoch + seconds(3))
    REQUIRE(step());
  const long double ref = w_cubic_ref(in_seconds(h.now - epoch), w_max, cwnd0) * 1000;
  CHECK(std::fabs(static_cast<long double>(h.c[0].cwnd()) - ref) <= ref * 0.1L);
  CHECK_EQ(h.c[0].stats().timeouts, 0u);
}
#endif
