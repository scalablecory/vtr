// tcp_test: selective acknowledgment; RACK-TLP (one file: RACK's cases use the SACK
// helpers, under the same guard). The scaffolding and the list of files are in
// tcp_test.hpp.
#include "tcp_test.hpp"

// --- selective acknowledgment (RFC 2018, RFC 6675) ----------------------------------------

#if VTR_TCP_SACK
namespace {
// An ACK from side 1 (ISS 5000, nothing sent) acknowledging `ack` with SACK `blocks`.
tcp::segment sack_ack(const harness& h, std::uint32_t ack,
                      std::initializer_list<std::pair<std::uint32_t, std::uint32_t>> blocks) {
  tcp::segment s;
  s.source_port = 80;
  s.destination_port = 1000;
  s.sequence = {5001};
  s.acknowledgment = {ack};
  s.flags = tcp::flag::ack;
  s.window = h.last[1].window;
  for (const auto& [b, e] : blocks)
    s.sack[s.sack_count++] = {{b}, {e}};
  return s;
}
// Side 0 has `n` bytes from 1001 in flight, all of them lost.
void in_flight(harness& h, std::size_t n) {
  h.c[0].write(pattern(n, 9));
  h.flush(0);
  h.w.q.clear();
}
} // namespace

TEST_CASE("tcp: SACK options round-trip; malformed ones are ignored (RFC 2018 2, 3)") {
  tcp::segment s;
  s.source_port = 1;
  s.destination_port = 2;
  s.flags = tcp::flag::ack;
  s.sack_count = 3;
  s.sack[0] = {{100}, {200}};
  s.sack[1] = {{300}, {400}};
  s.sack[2] = {{0xfffffff0u}, {0x10}};
  CHECK_EQ(tcp::header_length(s), 20u + 4u + 24u);
  std::vector<std::byte> b(tcp::header_length(s));
  tcp::write(b, s, A, B);
  const std::uint8_t head[4] = {1, 1, 5, 26}; // NOP, NOP, kind 5, length 2 + 3 * 8
  CHECK(std::memcmp(b.data() + 20, head, 4) == 0);
  auto p = tcp::parse(b, A, B, true);
  REQUIRE(p.has_value());
  REQUIRE(p->sack_count == 3u);
  for (unsigned i = 0; i < 3; ++i) {
    CHECK_EQ(p->sack[i].begin, s.sack[i].begin);
    CHECK_EQ(p->sack[i].end, s.sack[i].end);
  }
  CHECK(!p->sack_permitted);
  // Lengths that are not 2 + 8n (n >= 1), and SACK-permitted of the wrong length.
  for (const unsigned len : {2u, 9u, 11u, 15u}) {
    // Kind 5 of length `len` at 20, NOPs to 36, then SACK-permitted of length 3 (36 to 38).
    std::byte seg[20 + 20]{};
    seg[12] = std::byte{10 << 4};
    seg[13] = std::byte{tcp::flag::ack};
    seg[20] = std::byte{5};
    seg[21] = std::byte{static_cast<std::uint8_t>(len)};
    for (std::size_t i = 20 + len; i < 36; ++i)
      seg[i] = std::byte{1};
    seg[36] = std::byte{4};
    seg[37] = std::byte{3};
    auto q = tcp::parse(seg, A, B, false);
    REQUIRE(q.has_value());
    CHECK_EQ(q->sack_count, 0u);
    CHECK(!q->sack_permitted);
  }
}

TEST_CASE("tcp: SACK is on only when both SYNs permit it (RFC 2018 2)") {
  {
    harness h;
    h.connect();
    CHECK(h.c[0].sack_on());
    CHECK(h.c[1].sack_on());
    CHECK(h.sent[0].front().seg.sack_permitted); // the SYN
    CHECK(h.sent[1].front().seg.sack_permitted); // the SYN-ACK
  }
  for (int side = 0; side < 2; ++side) {
    tcp::config off = test_config();
    off.sack = false;
    harness h(side == 0 ? off : test_config(), side == 1 ? off : test_config());
    h.connect();
    CHECK(!h.c[0].sack_on());
    CHECK(!h.c[1].sack_on());
    CHECK(!h.sent[1].front().seg.sack_permitted); // a SYN-ACK only answers a permitted SYN
    // Out-of-order data is then acknowledged without blocks.
    h.w.drop_nth = 2;
    auto d = pattern(6000, 3);
    std::vector<std::byte> g;
    REQUIRE(transfer(h, 0, d, g));
    CHECK(g == d);
    for (const auto& o : h.sent[1])
      CHECK_EQ(o.seg.sack_count, 0u);
  }
}

TEST_CASE("tcp: SACK blocks report the latest out-of-order segment first, four at most "
          "(three beside timestamps) (RFC 2018 3, 4)") {
  for (int ts = 0; ts < (tcp::has_timestamps ? 2 : 1); ++ts) {
#if VTR_TCP_TIMESTAMPS
    harness h(ts ? ts_config() : test_config(), ts ? ts_config() : test_config());
#else
    harness h;
#endif
    h.connect();
    const std::uint32_t seg = h.c[0].peer_mss();
    h.w.drop_set = {2, 4, 6, 8}; // the receiver gets 1, 3, 5, 7 and 9 of the first flight
    auto d = pattern(9 * seg, 4);
    std::vector<std::byte> g;
    REQUIRE(transfer(h, 0, d, g));
    CHECK(g == d);
    // The ACK of segment 9, the first with four ranges held.
    const tcp::segment* four = nullptr;
    for (const auto& o : h.sent[1])
      if (o.seg.sack_count > 0 && o.seg.sack[0].end == tcp::seq{1001 + 9 * seg}) {
        four = &o.seg;
        break;
      }
    REQUIRE(four != nullptr);
    CHECK_EQ(four->acknowledgment, (tcp::seq{1001 + seg}));
    const unsigned want = ts ? 3u : 4u;
    REQUIRE(four->sack_count == want);
    for (unsigned b = 0; b < want; ++b) { // segments 9, 7, 5 (and 3): latest first
      const std::uint32_t k = 8 - 2 * b;
      CHECK_EQ(four->sack[b].begin, (tcp::seq{1001 + k * seg}));
      CHECK_EQ(four->sack[b].end, (tcp::seq{1001 + (k + 1) * seg}));
    }
    CHECK_EQ(tcp::header_length(*four), 20u + (ts ? 12u : 0u) + 4u + 8u * want);
    // Once the holes are filled, ACKs carry no blocks.
    h.flush(1);
    CHECK_EQ(h.last[1].sack_count, 0u);
  }
}

TEST_CASE("tcp: with SACK the receiver never forgets a SACKed range: a fifth range's data is "
          "dropped instead (RFC 2018 8)") {
  // Reordered: the far segment (9) arrives first and is SACKed, then 1, 3 and 5 fill the
  // four ranges, then 7 needs a fifth. Forgetting segment 9 would be reneging: the sender
  // keeps it SACKed and does not resend it before its RTO (P9T-6). Segment 7 is dropped
  // instead, unSACKed, so the sender resends it.
  harness h;
  h.connect();
  const auto d = pattern(1000, 8);
  auto seg = [&](std::uint32_t k) {
    tcp::segment s;
    s.source_port = 1000;
    s.destination_port = 80;
    s.sequence = tcp::seq{1001 + k * 100};
    s.acknowledgment = tcp::seq{5001};
    s.flags = tcp::flag::ack;
    s.window = h.last[0].window;
    s.payload = std::span(d).subspan(k * 100, 100);
    return s;
  };
  auto sacked = [&](std::uint32_t k) {
    for (unsigned b = 0; b < h.last[1].sack_count; ++b)
      if (h.last[1].sack[b].begin <= tcp::seq{1001 + k * 100} &&
          tcp::seq{1001 + (k + 1) * 100} <= h.last[1].sack[b].end)
        return true;
    return false;
  };
  for (const std::uint32_t k : {9u, 1u, 3u, 5u, 7u}) {
    h.c[1].on_segment(seg(k), h.now);
    h.flush(1);
  }
  CHECK_EQ(h.c[1].stats().ranges_dropped, 1u);
  CHECK(!sacked(7)); // the new range, dropped
  for (const std::uint32_t k : {0u, 2u, 4u, 6u}) {
    h.c[1].on_segment(seg(k), h.now);
    h.flush(1);
    if (k < 6)
      CHECK(sacked(9)); // still reported
  }
  CHECK_EQ(h.c[1].readable_bytes(), 700u); // up to the dropped segment 7
  h.c[1].on_segment(seg(7), h.now);        // resent
  h.c[1].on_segment(seg(8), h.now);
  CHECK_EQ(h.c[1].readable_bytes(), 1000u); // segment 9 was kept
  std::byte got[1000];
  CHECK_EQ(h.c[1].read(got), 1000u);
  CHECK(std::memcmp(got, d.data(), 1000) == 0);
}

TEST_CASE("tcp: with SACK, every lost hole is resent within one round trip (RFC 6675)") {
  // Segments 2, 4 and 6 of the first flight (ten segments: the receive window and send
  // buffer are larger than the initial window) are lost: holes at 2001, 4001 and 6001. Four
  // segments are SACKed above the last, so all three are lost by IsLost within the round trip, 10
  // ms.
  duration spread[2];
  for (int sack = 0; sack < 2; ++sack) {
    tcp::config cfg = test_config();
    cfg.sack = sack == 1;
    harness h(cfg, cfg, 8192, 16384, 16384);
    h.connect();
    h.w.drop_set = {2, 4, 6};
    auto d = pattern(20000, 6);
    std::vector<std::byte> g;
    REQUIRE(transfer(h, 0, d, g));
    CHECK(g == d);
    CHECK_EQ(h.c[0].stats().timeouts, 0u);
    CHECK_EQ(h.c[0].stats().fast_retransmits, 1u);
    CHECK_EQ(h.c[0].stats().retransmissions, 3u);
    CHECK_EQ(h.c[0].stats().sack_retransmissions, sack ? 2u : 0u);
    // When each hole was sent the second time.
    instant resent[3]{instant::max(), instant::max(), instant::max()};
    unsigned times[3]{};
    for (std::size_t i = 0; i < h.sent[0].size(); ++i)
      for (unsigned k = 0; k < 3; ++k)
        if (h.sent[0][i].seg.sequence == tcp::seq{2001 + 2000 * k} &&
            h.sent[0][i].payload_length > 0 && ++times[k] == 2)
          resent[k] = h.sent_at[0][i];
    REQUIRE(resent[2] != instant::max());
    spread[sack] = resent[2] - resent[0];
  }
  CHECK(spread[1] < milliseconds(10));  // SACK: the three within one round trip
  CHECK(spread[0] >= milliseconds(20)); // NewReno: one a round trip
}

TEST_CASE("tcp: one ACK SACKing more than two segments starts recovery (RFC 6675 IsLost)") {
  harness h;
  h.connect();
  in_flight(h, 5000);
  h.c[0].on_segment(sack_ack(h, 1001, {{2001, 5001}}), h.now); // one duplicate ACK
  CHECK_EQ(h.c[0].stats().fast_retransmits, 1u);
  auto o = h.c[0].next_output(h.now);
  REQUIRE(o.has_value());
  CHECK_EQ(o->seg.sequence, tcp::seq{1001});
  CHECK_EQ(o->payload_length, 1000u);
  // Two segments' worth is not enough.
  harness k;
  k.connect();
  in_flight(k, 5000);
  k.c[0].on_segment(sack_ack(k, 1001, {{2001, 4001}}), k.now);
  CHECK_EQ(k.c[0].stats().fast_retransmits, 0u);
}

TEST_CASE("tcp: SACK blocks outside what is outstanding are ignored") {
  for (int which = 0; which < 2; ++which) {
    harness h;
    h.connect();
    in_flight(h, 5000);
    // Beyond SND.MAX (6001), or a D-SACK (RFC 2883) below the ACK: neither names a hole.
    const auto ack =
        which == 0 ? sack_ack(h, 1001, {{2001, 6501}}) : sack_ack(h, 2001, {{1001, 2001}});
    h.c[0].on_segment(ack, h.now);
    h.c[0].on_segment(sack_ack(h, which == 0 ? 1001 : 2001, {}), h.now);
    CHECK_EQ(h.c[0].stats().fast_retransmits, 0u);
  }
  // A block wholly below the ACK beside three others counts for nothing: three
  // half-segments SACKed (1500 bytes, not lost), then a fourth (2100 bytes: lost). (Were
  // it kept, clipped to an empty range, it would count for nothing either and go with the
  // next ACK's pruning: the check in sack_update is a guard, and its mutation equivalent.)
  harness h;
  h.connect();
  in_flight(h, 8000);
  h.c[0].on_segment(sack_ack(h, 1001, {{100, 900}, {2001, 2501}, {3001, 3501}, {4001, 4501}}),
                    h.now);
  CHECK_EQ(h.c[0].stats().fast_retransmits, 0u);
  h.c[0].on_segment(sack_ack(h, 1001, {{5001, 5601}}), h.now);
  CHECK_EQ(h.c[0].stats().fast_retransmits, 1u);
}

TEST_CASE("tcp: SACK resends the next lost hole, and again if the host refused it") {
  harness h;
  h.connect();
  in_flight(h, 6000);
  // Holes [1001, 2001) and [3001, 4001); 4000 bytes SACKed.
  const auto ack = sack_ack(h, 1001, {{2001, 3001}, {4001, 7001}});
  h.c[0].on_segment(ack, h.now);
  auto first = h.c[0].next_output(h.now);
  REQUIRE(first.has_value());
  CHECK_EQ(first->seg.sequence, tcp::seq{1001});
  h.c[0].on_segment(ack, h.now); // the next duplicate clocks out the second hole
  auto second = h.c[0].next_output(h.now);
  REQUIRE(second.has_value());
  CHECK_EQ(second->seg.sequence, tcp::seq{3001});
  CHECK_EQ(second->payload_length, 1000u);
  CHECK_EQ(h.c[0].stats().sack_retransmissions, 1u);
  h.c[0].not_sent(*second);
  auto again = h.c[0].next_output(h.now);
  REQUIRE(again.has_value());
  CHECK_EQ(again->seg.sequence, tcp::seq{3001});
  // Nothing further is lost: the next duplicate sends nothing more of the holes.
  h.c[0].on_segment(ack, h.now);
  auto none = h.c[0].next_output(h.now);
  CHECK(!none.has_value() || none->payload_length == 0);

  // A hole with one segment SACKed above it, [5001, 6001), is not lost (IsLost): only
  // SND.UNA's goes, and the duplicates that follow send nothing.
  harness k;
  k.connect();
  in_flight(k, 6000);
  const auto ack2 = sack_ack(k, 1001, {{2001, 5001}, {6001, 7001}});
  k.c[0].on_segment(ack2, k.now);
  auto una = k.c[0].next_output(k.now);
  REQUIRE(una.has_value());
  CHECK_EQ(una->seg.sequence, tcp::seq{1001});
  for (int i = 0; i < 3; ++i) {
    k.c[0].on_segment(ack2, k.now);
    while (auto o = k.c[0].next_output(k.now))
      CHECK_EQ(o->payload_length, 0u);
  }
  CHECK_EQ(k.c[0].stats().sack_retransmissions, 0u);
}

TEST_CASE("tcp: after a timeout SACKed data is sent again; the scoreboard is cleared "
          "(RFC 2018 8)") {
  harness h;
  h.connect();
  in_flight(h, 3000);
  h.c[0].on_segment(sack_ack(h, 1001, {{2001, 3001}}), h.now);
  h.now = h.c[0].next_deadline();
  h.c[0].on_timer(h.now);
  CHECK_EQ(h.c[0].stats().sack_cleared, 1u);
  auto o = h.c[0].next_output(h.now);
  REQUIRE(o.has_value());
  CHECK_EQ(o->seg.sequence, tcp::seq{1001});
  // The receiver reneged on [2001, 3001): it acknowledges only the resent segment.
  h.c[0].on_segment(sack_ack(h, 2001, {}), h.now);
  bool resent = false;
  while (auto p = h.c[0].next_output(h.now))
    resent |= p->seg.sequence == tcp::seq{2001} && p->payload_length > 0;
  CHECK(resent);
}

TEST_CASE("tcp: a data segment carrying SACK blocks gives up payload for them") {
  harness h;
  h.connect();
  h.w.drop_nth = 1; // side 1 holds side 0's second segment out of order
  h.c[0].write(pattern(2000, 2));
  h.flush(0);
  REQUIRE(h.run_until([&] { return h.w.q.empty(); }));
  h.c[1].write(pattern(3000, 3));
  h.flush(1);
  const tcp::outgoing* with = nullptr;
  for (const auto& o : h.sent[1])
    if (o.payload_length > 0 && o.seg.sack_count > 0) {
      with = &o;
      break;
    }
  REQUIRE(with != nullptr);
  CHECK_EQ(with->seg.sack_count, 1u);
  CHECK_EQ(with->payload_length, 1000u - 12u); // the MSS, less the option's 12 bytes
}

TEST_CASE("tcp: SACK: two lost segments side by side are resent one a duplicate ACK") {
  harness h;
  h.connect();
  in_flight(h, 5000); // A to E; A and B lost
  const auto cde = sack_ack(h, 1001, {{3001, 6001}});
  h.c[0].on_segment(cde, h.now);
  auto a = h.c[0].next_output(h.now);
  REQUIRE(a.has_value());
  CHECK_EQ(a->seg.sequence, tcp::seq{1001});
  h.c[0].on_segment(cde, h.now); // B is lost too (IsLost), not yet resent
  auto b = h.c[0].next_output(h.now);
  REQUIRE(b.has_value());
  CHECK_EQ(b->seg.sequence, tcp::seq{2001});
}

// --- RACK-TLP (RFC 8985) -------------------------------------------------------------------

#if VTR_TCP_RACK
TEST_CASE("tcp: RACK: a segment sent before a SACKed one is lost after its RTT and a "
          "quarter more (RFC 8985 6.2)") {
  for (int rack = 0; rack < 2; ++rack) {
    const tcp::config cfg = rack ? rack_config() : test_config();
    harness h(cfg, cfg);
    h.connect();
    in_flight(h, 3000); // 1001 to 4001, at t0
    const instant t0 = h.now;
    h.now = t0 + milliseconds(10);
    // One segment SACKed: not enough for IsLost, nor yet for RACK (the reordering window
    // is a quarter of the least RTT, 10 ms).
    h.c[0].on_segment(sack_ack(h, 1001, {{2001, 3001}}), h.now);
    CHECK_EQ(h.c[0].stats().fast_retransmits, 0u);
    if (!rack) {
      CHECK(h.c[0].next_deadline() > t0 + milliseconds(100)); // the RTO alone
      continue;
    }
    REQUIRE(h.c[0].next_deadline() == t0 + microseconds(12500));
    h.now = h.c[0].next_deadline();
    h.c[0].on_timer(h.now);
    CHECK_EQ(h.c[0].stats().fast_retransmits, 1u);
    CHECK_EQ(h.c[0].stats().rack_recoveries, 1u);
    auto o = h.c[0].next_output(h.now);
    REQUIRE(o.has_value());
    CHECK_EQ(o->seg.sequence, tcp::seq{1001});
    CHECK_EQ(o->payload_length, 1000u);
    // 3001, sent with the SACKed segment but above it, is not lost by RACK.
    auto p = h.c[0].next_output(h.now);
    CHECK(!p.has_value() || p->payload_length == 0);
  }
}

TEST_CASE("tcp: RACK: a lost retransmission is found and resent without a timeout "
          "(RFC 8985 6.2)") {
  for (int rack = 0; rack < 2; ++rack) {
    const tcp::config cfg = rack ? rack_config() : test_config();
    // Where the hole at 2001 is sent the second time, with only the original dropped.
    std::uint32_t second = 0;
    {
      harness h(cfg, cfg, 8192, 16384, 16384);
      h.connect();
      h.w.drop_set = {2};
      auto d = pattern(20000, 4);
      std::vector<std::byte> g;
      REQUIRE(transfer(h, 0, d, g));
      std::uint32_t k = 0, times = 0;
      for (const auto& o : h.sent[0])
        if (o.payload_length > 0 && ++k && o.seg.sequence == tcp::seq{2001} && ++times == 2)
          second = k;
      REQUIRE(second != 0);
    }
    harness h(cfg, cfg, 8192, 16384, 16384);
    h.connect();
    h.w.drop_set = {2, second}; // the retransmission is lost too
    auto d = pattern(20000, 4);
    std::vector<std::byte> g;
    REQUIRE(transfer(h, 0, d, g));
    CHECK(g == d);
    if (rack) {
      CHECK_EQ(h.c[0].stats().timeouts, 0u);
      CHECK_EQ(h.c[0].stats().rack_lost_retransmissions, 1u);
    } else {
      CHECK_EQ(h.c[0].stats().timeouts, 1u); // RFC 6675 alone waits for the RTO
    }
  }
}

TEST_CASE("tcp: RACK: in recovery a hole is lost at once, unless reordering was seen: a "
          "quarter RTT later then (RFC 8985 6.2 step 4)") {
  for (int reorder = 0; reorder < 2; ++reorder) {
    // A high ISS: RACK's sequence state starts from it (sequence compares are modular).
    constexpr std::uint32_t o = 0x80000000u;
    harness h(rack_config(), rack_config(), 8192, 16384, 16384);
    h.connect(1000 + o);
    in_flight(h, 7000); // A to G: 1001 to 8001 (plus o), at t0
    const instant t0 = h.now;
    h.now = t0 + milliseconds(10);
    if (reorder) // B before A
      h.c[0].on_segment(sack_ack(h, 1001 + o, {{2001 + o, 3001 + o}}), h.now);
    h.c[0].on_segment(sack_ack(h, 3001 + o, {}), h.now);
    // D, E and G SACKed: C is lost by IsLost; F, with one segment SACKed above it, is not.
    const auto dup = sack_ack(h, 3001 + o, {{4001 + o, 6001 + o}, {7001 + o, 8001 + o}});
    h.c[0].on_segment(dup, h.now);
    CHECK_EQ(h.c[0].stats().fast_retransmits, 1u);
    auto c = h.c[0].next_output(h.now);
    REQUIRE(c.has_value());
    CHECK_EQ(c->seg.sequence, tcp::seq{3001 + o});
    // Another ACK, with data (not a duplicate): F goes now, unless reordering was seen.
    auto more = dup;
    const std::byte one[1]{};
    more.payload = one;
    h.c[0].on_segment(more, h.now);
    auto f = h.c[0].next_output(h.now);
    if (!reorder) {
      REQUIRE(f.has_value());
      CHECK_EQ(f->seg.sequence, tcp::seq{6001 + o});
      CHECK_EQ(f->payload_length, 1000u);
      continue;
    }
    CHECK(!f.has_value() || f->payload_length == 0);
    REQUIRE(h.c[0].next_deadline() == t0 + microseconds(12500));
    h.now = h.c[0].next_deadline();
    h.c[0].on_timer(h.now);
    auto g = h.c[0].next_output(h.now);
    REQUIRE(g.has_value());
    CHECK_EQ(g->seg.sequence, tcp::seq{6001 + o});
  }
}

TEST_CASE("tcp: RACK: a retransmission lost again is resent, and holes above the highest "
          "SACK are found (RFC 8985 6.2)") {
  harness h(rack_config(), rack_config(), 8192, 16384, 16384);
  h.connect();
  in_flight(h, 6000); // A to F: 1001 to 7001, at t0
  const instant t0 = h.now;
  h.now = t0 + milliseconds(10);
  const auto bd = sack_ack(h, 1001, {{2001, 3001}, {4001, 5001}}); // B and D
  h.c[0].on_segment(bd, h.now);
  // A and C are lost a quarter RTT later; E and F (above D) are not.
  REQUIRE(h.c[0].next_deadline() == t0 + microseconds(12500));
  h.now = h.c[0].next_deadline();
  h.c[0].on_timer(h.now);
  auto a = h.c[0].next_output(h.now);
  REQUIRE(a.has_value());
  CHECK_EQ(a->seg.sequence, tcp::seq{1001});
  h.c[0].on_segment(bd, h.now); // a duplicate clocks out the next hole: C, not A again
  auto c = h.c[0].next_output(h.now);
  REQUIRE(c.has_value());
  CHECK_EQ(c->seg.sequence, tcp::seq{3001});
  auto none = h.c[0].next_output(h.now);
  CHECK(!none.has_value() || none->payload_length == 0);
  // C's retransmission is SACKed, A's is not: A was lost again, and E and F, sent before
  // C's retransmission, are lost too.
  h.now = h.now + milliseconds(10);
  const auto bcd = sack_ack(h, 1001, {{2001, 5001}});
  h.c[0].on_segment(bcd, h.now);
  auto a2 = h.c[0].next_output(h.now);
  REQUIRE(a2.has_value());
  CHECK_EQ(a2->seg.sequence, tcp::seq{1001});
  CHECK_EQ(h.c[0].stats().rack_lost_retransmissions, 1u);
  h.c[0].on_segment(bcd, h.now);
  auto e = h.c[0].next_output(h.now);
  REQUIRE(e.has_value());
  CHECK_EQ(e->seg.sequence, tcp::seq{5001});
  CHECK_EQ(e->payload_length, 1000u);
  CHECK_EQ(h.c[0].stats().timeouts, 0u);
}

TEST_CASE("tcp: RACK: an ACK for a retransmission sooner than the least RTT is no sample "
          "(RFC 8985 6.2 step 2)") {
  harness h(rack_config(), rack_config(), 8192, 16384, 16384);
  h.connect();
  in_flight(h, 3000); // A to C, at t0
  const instant t0 = h.now;
  h.now = t0 + milliseconds(10);
  h.c[0].on_segment(sack_ack(h, 2001, {}), h.now); // A: the least RTT is 10 ms
  // The probe, two SRTTs later, sends C again; C's original was only late, and its SACK
  // comes 1 ms after the probe. Taken as the probe's, it would make B lost.
  REQUIRE(h.c[0].next_deadline() == t0 + milliseconds(30));
  h.now = h.c[0].next_deadline();
  h.c[0].on_timer(h.now);
  auto p = h.c[0].next_output(h.now);
  REQUIRE(p.has_value());
  CHECK_EQ(p->seg.sequence, tcp::seq{3001});
  h.now = h.now + milliseconds(1);
  h.c[0].on_segment(sack_ack(h, 2001, {{3001, 4001}}), h.now);
  CHECK_EQ(h.c[0].stats().fast_retransmits, 0u);
  auto none = h.c[0].next_output(h.now);
  CHECK(!none.has_value() || none->payload_length == 0);
}

TEST_CASE("tcp: RACK: the transmission log is bounded; the neighbours sent closest together "
          "merge, at the later time") {
  tcp::config cfg = rack_config();
  cfg.initial_window = 20;
  harness h(cfg, cfg, 8192, 32768, 32768);
  h.connect();
  const instant t0 = h.now;
  for (unsigned i = 0; i < 17; ++i) { // a segment a millisecond: one more than the log holds
    h.c[0].write(pattern(1000, i));
    h.flush(0);
    h.now = h.now + milliseconds(1);
  }
  h.w.q.clear();
  // The first two merged, "sent" at t0 + 1 ms. The third is SACKed 10 ms after it left.
  h.now = t0 + milliseconds(12);
  const auto third = sack_ack(h, 1001, {{3001, 4001}});
  h.c[0].on_segment(third, h.now);
  REQUIRE(h.c[0].next_deadline() == t0 + microseconds(13500)); // 1 + 10 + 2.5 ms
  h.now = h.c[0].next_deadline();
  h.c[0].on_timer(h.now);
  auto o = h.c[0].next_output(h.now);
  REQUIRE(o.has_value());
  CHECK_EQ(o->seg.sequence, tcp::seq{1001}); // the merged record covers the first
  h.c[0].on_segment(third, h.now);
  auto p = h.c[0].next_output(h.now);
  REQUIRE(p.has_value());
  CHECK_EQ(p->seg.sequence, tcp::seq{2001}); // and the second
}

TEST_CASE("tcp: RACK: a byte's latest transmission is the one judged") {
  // A partial ACK leaves SND.UNA inside A; the rest of A goes again, and that send, not
  // A's first, decides whether it is lost.
  harness h(rack_config(), rack_config(), 8192, 16384, 16384);
  h.connect();
  in_flight(h, 3000); // A to C, at t0
  const instant t0 = h.now;
  h.now = t0 + milliseconds(10);
  const auto half = sack_ack(h, 1501, {{2001, 3001}});
  h.c[0].on_segment(half, h.now);
  h.now = h.c[0].next_deadline();
  REQUIRE(h.now == t0 + microseconds(12500));
  h.c[0].on_timer(h.now);
  auto a = h.c[0].next_output(h.now);
  REQUIRE(a.has_value());
  CHECK_EQ(a->seg.sequence, tcp::seq{1501});
  CHECK_EQ(a->payload_length, 500u);
  h.c[0].on_segment(half, h.now); // sent just now: not lost
  auto none = h.c[0].next_output(h.now);
  CHECK(!none.has_value() || none->payload_length == 0);
}

TEST_CASE("tcp: TLP: a lost last segment is repaired by a probe, not a timeout (RFC 8985 7)") {
  for (int rack = 0; rack < 2; ++rack) {
    const tcp::config cfg = rack ? rack_config() : test_config();
    harness h(cfg, cfg, 8192, 16384, 16384);
    h.connect();
    h.w.drop_set = {10}; // the last of the ten
    auto d = pattern(10000, 5);
    std::vector<std::byte> g;
    REQUIRE(transfer(h, 0, d, g));
    CHECK(g == d);
    // Until the last ACK reaches the sender.
    REQUIRE(h.run_until([&] { return h.w.q.empty() && h.c[0].next_deadline() == instant::max(); }));
    CHECK_EQ(h.c[0].stats().retransmissions, 1u);
    CHECK_EQ(h.c[0].stats().timeouts, rack ? 0u : 1u);
    CHECK_EQ(h.c[0].stats().tlp_probes, rack ? 1u : 0u);
    // The probe's ACK is exactly its end: that could be the original's, late, so the
    // episode waits (RFC 8985 7.4.2); the next ACK past it, with no D-SACK, says the probe
    // repaired a loss, and the window is cut.
    CHECK_EQ(h.c[0].stats().tlp_recoveries, 0u);
    const std::uint32_t before = h.c[0].cwnd();
    auto more = pattern(500, 6);
    std::vector<std::byte> g2;
    REQUIRE(transfer(h, 0, more, g2));
    REQUIRE(h.run_until([&] { return h.w.q.empty() && h.c[0].next_deadline() == instant::max(); }));
    CHECK_EQ(h.c[0].stats().tlp_recoveries, rack ? 1u : 0u);
    if (rack)
      CHECK(h.c[0].cwnd() < before);
  }
}

TEST_CASE("tcp: TLP: two lost at the tail; the probe's SACK lets RACK resend the other") {
  harness h(rack_config(), rack_config(), 8192, 16384, 16384);
  h.connect();
  h.w.drop_set = {9, 10};
  auto d = pattern(10000, 6);
  std::vector<std::byte> g;
  REQUIRE(transfer(h, 0, d, g));
  CHECK(g == d);
  REQUIRE(h.run_until([&] { return h.w.q.empty() && h.c[0].next_deadline() == instant::max(); }));
  CHECK_EQ(h.c[0].stats().timeouts, 0u);
  CHECK_EQ(h.c[0].stats().tlp_probes, 1u);
  CHECK_EQ(h.c[0].stats().rack_recoveries, 1u);
  CHECK_EQ(h.c[0].stats().tlp_recoveries, 0u); // recovery cut the window, once
  CHECK_EQ(h.c[0].stats().retransmissions, 2u);
}

TEST_CASE("tcp: TLP: the probe is new data past the congestion window when there is some, "
          "after two SRTTs; refused by the host, it is owed again") {
  harness h(rack_config(), rack_config(), 8192, 16384, 16384);
  h.connect();
  in_flight(h, 12000); // ten segments go (the initial window); two wait
  const instant t0 = h.now;
  CHECK_EQ(h.sent[0].back().seg.sequence, tcp::seq{10001}); // the tenth segment, last
  REQUIRE(h.c[0].next_deadline() == t0 + h.c[0].stats().srtt * 2);
  h.now = h.c[0].next_deadline();
  h.c[0].on_timer(h.now);
  auto o = h.c[0].next_output(h.now);
  REQUIRE(o.has_value());
  CHECK_EQ(o->seg.sequence, tcp::seq{11001});
  CHECK_EQ(o->payload_length, 1000u);
  CHECK_EQ(h.c[0].stats().tlp_probes, 1u);
  CHECK(!h.c[0].next_output(h.now).has_value()); // one probe
  h.c[0].not_sent(*o);
  auto again = h.c[0].next_output(h.now);
  REQUIRE(again.has_value());
  CHECK_EQ(again->seg.sequence, tcp::seq{11001});
  CHECK_EQ(h.c[0].stats().timeouts, 0u);
  // An ACK short of the probe: no second probe while it is out; the RTO runs.
  h.now = h.now + milliseconds(10);
  h.c[0].on_segment(sack_ack(h, 2001, {}), h.now);
  CHECK(h.c[0].next_deadline() == h.now + h.c[0].stats().rto);
}

TEST_CASE("tcp: TLP: no probe in the recovery after a timeout (RFC 8985 7.2)") {
  harness h(rack_config(), rack_config());
  h.connect();
  in_flight(h, 3000);             // A to C, all lost
  h.now = h.c[0].next_deadline(); // the probe: C again
  h.c[0].on_timer(h.now);
  REQUIRE(h.c[0].next_output(h.now).has_value());
  CHECK_EQ(h.c[0].stats().tlp_probes, 1u);
  h.now = h.c[0].next_deadline(); // lost too: the RTO; A goes again
  h.c[0].on_timer(h.now);
  CHECK_EQ(h.c[0].stats().timeouts, 1u);
  auto a = h.c[0].next_output(h.now);
  REQUIRE(a.has_value());
  CHECK_EQ(a->seg.sequence, tcp::seq{1001});
  // A arrives; B and C are still to be resent: the RTO guards them, no probe.
  h.now = h.now + milliseconds(10);
  h.c[0].on_segment(sack_ack(h, 2001, {}), h.now);
  CHECK(h.c[0].next_deadline() == h.now + h.c[0].stats().rto);
}

TEST_CASE("tcp: TLP: a FIN alone outstanding gets no probe; the RTO resends it") {
  harness h(rack_config(), rack_config());
  h.connect();
  in_flight(h, 1000);
  h.now = h.now + milliseconds(10);
  h.c[0].on_segment(sack_ack(h, 2001, {}), h.now);
  h.c[0].shutdown_write();
  auto fin = h.c[0].next_output(h.now);
  REQUIRE(fin.has_value());
  CHECK(fin->seg.has(tcp::flag::fin));
  h.c[0].on_segment(sack_ack(h, 2001, {}), h.now); // an ACK while the FIN is out
  h.now = h.c[0].next_deadline();
  h.c[0].on_timer(h.now);
  CHECK_EQ(h.c[0].stats().timeouts, 1u);
  CHECK_EQ(h.c[0].stats().tlp_probes, 0u);
  auto again = h.c[0].next_output(h.now);
  REQUIRE(again.has_value());
  CHECK(again->seg.has(tcp::flag::fin));
}

TEST_CASE("tcp: TLP: a timeout ends the probe's episode; the window is cut once") {
  harness h(rack_config(), rack_config());
  h.connect();
  in_flight(h, 2000);
  h.now = h.now + milliseconds(10);
  h.c[0].on_segment(sack_ack(h, 2001, {}), h.now);
  h.now = h.c[0].next_deadline();
  h.c[0].on_timer(h.now);
  auto probe = h.c[0].next_output(h.now);
  REQUIRE(probe.has_value());
  CHECK_EQ(h.c[0].stats().tlp_probes, 1u);
  // The probe is lost too: the RTO.
  h.now = h.c[0].next_deadline();
  h.c[0].on_timer(h.now);
  CHECK_EQ(h.c[0].stats().timeouts, 1u);
  auto resent = h.c[0].next_output(h.now);
  REQUIRE(resent.has_value());
  CHECK_EQ(resent->seg.sequence, tcp::seq{2001});
  h.now = h.now + milliseconds(10);
  h.c[0].on_segment(sack_ack(h, 3001, {}), h.now);
  CHECK_EQ(h.c[0].stats().tlp_recoveries, 0u);
}

TEST_CASE("tcp: TLP: a D-SACK for the probe means the original arrived: no window cut "
          "(RFC 8985 7.4)") {
  // How the episode ends (7.4.2): 0, the D-SACK on the ACK of the probe's end; 1, the
  // original's late ACK at exactly the probe's end, then the probe's D-SACK; 2, that late
  // ACK, then a duplicate ACK without SACK blocks (a receiver without D-SACK); 3, that
  // late ACK, then an ACK past the probe's end without a D-SACK: a repaired loss, cut.
  for (int end = 0; end < 4; ++end) {
    harness h(rack_config(), rack_config());
    h.connect();
    in_flight(h, 2000); // 1001 to 3001
    h.now = h.now + milliseconds(10);
    h.c[0].on_segment(sack_ack(h, 2001, {}), h.now);
    // One segment out: the probe timer waits two SRTTs and a delayed ACK (220 ms), at most
    // until the RTO (200 ms).
    CHECK(h.c[0].stats().srtt * 2 + milliseconds(200) > h.c[0].stats().rto);
    CHECK(h.c[0].next_deadline() == h.now + h.c[0].stats().rto);
    h.now = h.c[0].next_deadline();
    h.c[0].on_timer(h.now);
    auto o = h.c[0].next_output(h.now);
    REQUIRE(o.has_value());
    CHECK_EQ(o->seg.sequence, tcp::seq{2001}); // the last segment again
    CHECK_EQ(o->payload_length, 1000u);
    CHECK_EQ(h.c[0].stats().tlp_probes, 1u);
    CHECK_EQ(h.c[0].stats().timeouts, 0u);
    const std::uint32_t before = h.c[0].cwnd();
    h.now = h.now + milliseconds(10);
    if (end == 0) {
      h.c[0].on_segment(sack_ack(h, 3001, {{2001, 3001}}), h.now);
    } else {
      h.c[0].on_segment(sack_ack(h, 3001, {}), h.now); // the original's, late
      CHECK_EQ(h.c[0].stats().tlp_recoveries, 0u);
      CHECK_EQ(h.c[0].cwnd(), before);
      h.now = h.now + milliseconds(1);
      if (end == 1) {
        h.c[0].on_segment(sack_ack(h, 3001, {{2001, 3001}}), h.now);
      } else if (end == 2) {
        h.c[0].on_segment(sack_ack(h, 3001, {}), h.now);
      } else {
        h.c[0].write(pattern(500, 3)); // 3001 to 3501
        while (h.c[0].next_output(h.now)) {
        }
        h.c[0].on_segment(sack_ack(h, 3501, {}), h.now);
      }
    }
    CHECK_EQ(h.c[0].stats().tlp_recoveries, end == 3 ? 1u : 0u);
    if (end == 3)
      CHECK(h.c[0].cwnd() < before);
    else
      CHECK(h.c[0].cwnd() >= before);
    if (end == 2) { // the episode is over: new data acknowledged later is no repair
      h.c[0].write(pattern(500, 3));
      while (h.c[0].next_output(h.now)) {
      }
      h.c[0].on_segment(sack_ack(h, 3501, {}), h.now);
      CHECK_EQ(h.c[0].stats().tlp_recoveries, 0u);
    }
  }
}
#endif
#endif
