// tcp_test: segments that arrive late and are not lost: RACK's reordering window, what a
// D-SACK proves of it, and what the sender sends while it waits (RFC 8985 6.2 step 4,
// decision 0234). The scaffolding and the list of files are in tcp_test.hpp.
#include "tcp_test.hpp"

// --- late segments (RFC 8985 6.2 step 4, RFC 2883) ----------------------------------------

#if VTR_TCP_RACK
namespace {
constexpr duration quarter = microseconds(2500); // of the 10 ms round trip

tcp::config late_config() {
  tcp::config cfg = rack_config();
  cfg.initial_window = 10;
  return cfg;
}
// Side 0 is the one that sends; with `passive`, side 1 opened the connection.
struct late_harness : harness {
  explicit late_harness(std::uint32_t iss = 1000, bool passive = false)
      : harness(late_config(), late_config(), 8192, 32768, 32768) {
    if (!passive) {
      connect(iss);
      return;
    }
    c[1].open_active({5000}, now, 0);
    flush(1);
    const packet p = std::move(w.on_way.front());
    w.on_way.pop_front();
    now = p.at;
    const auto syn = tcp::parse(p.bytes, B, A, true);
    VTR_ASSERT(syn);
    c[0].open_passive(*syn, {iss}, now, 0);
    VTR_ASSERT(run_until([&] { return c[0].current() == tcp::state::established; }));
  }
};
using block = std::pair<std::uint32_t, std::uint32_t>;

// The end of what side 0 has sent, its SND.UNA once all of it is acknowledged.
std::uint32_t acked(const harness& h) {
  tcp::seq end = h.sent[0].back().seg.sequence;
  for (const auto& o : h.sent[0])
    end = std::max(end, o.seg.sequence + static_cast<std::uint32_t>(o.payload_length));
  return end.v;
}
void ack(harness& h, std::uint32_t upto, std::initializer_list<block> blocks = {}) {
  h.c[0].on_segment(sack_ack(h, upto, blocks), h.now);
}
// The segments side 0 sends now, taken off the wire.
std::vector<tcp::outgoing> sends(harness& h) {
  const std::size_t before = h.sent[0].size();
  h.flush(0);
  h.w.on_way.clear();
  std::vector<tcp::outgoing> out;
  for (std::size_t i = before; i < h.sent[0].size(); ++i)
    if (h.sent[0][i].payload_length > 0)
      out.push_back(h.sent[0][i]);
  return out;
}
// The next timer's expiry.
void expire(harness& h) {
  h.now = h.c[0].next_deadline();
  h.c[0].on_timer(h.now);
}
// Two segments go (the least congestion window), and after a round trip the second is
// SACKed: how long RACK then waits for the first. Both are acknowledged at the end.
duration window(harness& h) {
  const std::uint32_t una = acked(h);
  in_flight(h, 2000);
  h.now = h.now + milliseconds(10);
  ack(h, una, {{una + 1000, una + 2000}});
  const duration waits = h.c[0].next_deadline() - h.now;
  ack(h, una + 2000);
  return waits;
}
// `count` segments go and the first is late: recovery resends it when the window is over,
// and then the ACK of them all comes. Returns the late segment's place.
block resent_in_vain(harness& h, std::uint32_t count = 2) {
  const std::uint32_t una = acked(h);
  const auto recoveries = h.c[0].stats().fast_retransmits;
  in_flight(h, count * 1000);
  h.now = h.now + milliseconds(10);
  ack(h, una, {{una + 1000, una + count * 1000}});
  if (h.c[0].stats().fast_retransmits == recoveries)
    expire(h);
  VTR_ASSERT(h.c[0].stats().fast_retransmits == recoveries + 1);
  const auto again = sends(h);
  VTR_ASSERT(!again.empty() && again[0].seg.sequence.v == una);
  ack(h, una + count * 1000);
  return {una, una + 1000};
}
// Two segments go, and the second arrives first: reordering seen (6.2 step 3).
void swapped(harness& h) {
  const duration waits = window(h);
  VTR_ASSERT(waits == quarter);
}
} // namespace

TEST_CASE("tcp: RACK: each round trip with a D-SACK for what recovery resent widens the "
          "reordering window by a quarter of the least RTT, to SRTT at most") {
  struct {
    std::uint32_t iss;
    bool passive;
  } const opens[] = {{1000, false},
                     {0x80001000, false},
                     {0xffffc000, false},
                     {0x80001000, true},
                     {0xffffc000, true}};
  for (const auto& [iss, passive] : opens) {
    late_harness h(iss, passive);
    CHECK_EQ(window(h).ns, quarter.ns);
    for (std::int64_t n = 2; n <= 6; ++n) {
      const block twice = resent_in_vain(h);
      ack(h, acked(h), {twice});
      const std::int64_t srtt = h.c[0].stats().srtt.ns;
      CHECK_EQ(window(h).ns, std::min(n * quarter.ns, srtt));
    }
  }
}

TEST_CASE("tcp: RACK: a D-SACK widens the reordering window after more than 2 GiB without one") {
  late_harness h;
  (void)send_half_the_space(h);
  const block twice = resent_in_vain(h);
  ack(h, acked(h), {twice});
  CHECK_EQ(window(h).ns, 2 * quarter.ns);
}

TEST_CASE("tcp: RACK: a round trip's second D-SACK widens nothing") {
  late_harness h;
  const block twice = resent_in_vain(h);
  const std::uint32_t una = acked(h);
  in_flight(h, 1000); // the round trip ends when this is acknowledged
  ack(h, una, {twice});
  ack(h, una, {twice});
  h.now = h.now + milliseconds(10);
  ack(h, una + 1000);
  CHECK_EQ(window(h).ns, 2 * quarter.ns);
  ack(h, acked(h), {twice});
  CHECK_EQ(window(h).ns, 3 * quarter.ns);
}

TEST_CASE("tcp: RACK: a D-SACK above the ACK, inside the second block, counts too "
          "(RFC 2883 4.2)") {
  late_harness h;
  const std::uint32_t una = acked(h);
  in_flight(h, 8000);
  h.now = h.now + milliseconds(10);
  // The first and the third are missing; both go again.
  const auto holes = {block{una + 3000, una + 8000}, block{una + 1000, una + 2000}};
  ack(h, una, holes);
  CHECK_EQ(sends(h).size(), 1u);
  ack(h, una, holes);
  const auto third = sends(h);
  REQUIRE(third.size() == 1u);
  CHECK_EQ(third[0].seg.sequence.v, una + 2000);
  ack(h, una, {{una + 1000, una + 8000}});                           // the third came, late
  ack(h, una, {{una + 2000, una + 3000}, {una + 1000, una + 8000}}); // and its copy
  ack(h, una + 8000);
  CHECK_EQ(window(h).ns, 2 * quarter.ns);
}

TEST_CASE("tcp: RACK: a wide reordering window lasts 16 recoveries without a D-SACK") {
  late_harness h;
  const block twice = resent_in_vain(h);
  ack(h, acked(h), {twice});
  for (int i = 0; i < 15; ++i)
    (void)resent_in_vain(h);
  CHECK_EQ(window(h).ns, 2 * quarter.ns);
  (void)resent_in_vain(h);
  CHECK_EQ(window(h).ns, quarter.ns);
}

TEST_CASE("tcp: RACK: a D-SACK that proves nothing late leaves the reordering window") {
  { // for a segment that recovery did not resend
    late_harness h;
    const block a = resent_in_vain(h);
    ack(h, acked(h), {{a.first + 1000, a.second + 1000}});
    ack(h, acked(h), {{a.first, a.second + 1000}});
    CHECK_EQ(window(h).ns, quarter.ns);
  }
  { // for what an earlier recovery resent
    late_harness h;
    const block a = resent_in_vain(h);
    (void)resent_in_vain(h);
    ack(h, acked(h), {a});
    CHECK_EQ(window(h).ns, quarter.ns);
  }
  { // a block that ends before it begins
    late_harness h;
    const block a = resent_in_vain(h);
    ack(h, acked(h), {{a.second, a.first}});
    CHECK_EQ(window(h).ns, quarter.ns);
  }
  { // no D-SACK, but an old ACK that comes late, with the blocks of its time
    late_harness h;
    const std::uint32_t una = acked(h);
    in_flight(h, 6000);
    h.now = h.now + milliseconds(10);
    ack(h, una, {{una + 2000, una + 6000}}); // the first two are missing
    CHECK_EQ(sends(h).size(), 1u);
    ack(h, una, {{una + 2000, una + 6000}});
    CHECK_EQ(sends(h).size(), 1u);
    ack(h, una + 6000);
    ack(h, una, {{una + 1000, una + 2000}});
    CHECK_EQ(window(h).ns, quarter.ns);
  }
  { // for what a timeout resent
    late_harness h;
    const std::uint32_t una = acked(h);
    in_flight(h, 5000);
    h.now = h.now + milliseconds(10);
    ack(h, una, {{una + 1000, una + 5000}});
    CHECK_EQ(sends(h).size(), 1u);
    while (h.c[0].stats().timeouts == 0)
      expire(h);
    (void)sends(h);
    ack(h, una + 5000, {{una, una + 1000}});
    h.now = h.now + milliseconds(10);
    CHECK_EQ(window(h).ns, quarter.ns);
  }
}

TEST_CASE("tcp: RACK: a D-SACK for a tail loss probe's segment widens nothing, though "
          "recovery sent it again") {
  late_harness h;
  const std::uint32_t una = acked(h);
  in_flight(h, 3000);
  expire(h);
  const auto probe = sends(h); // the third again
  CHECK_EQ(h.c[0].stats().tlp_probes, 1u);
  REQUIRE(probe.size() == 1u);
  CHECK_EQ(probe[0].seg.sequence.v, una + 2000);
  in_flight(h, 1000);
  h.now = h.now + milliseconds(10);
  ack(h, una, {{una + 3000, una + 4000}}); // the new one alone came: three lost
  for (int i = 0; i < 4; ++i) {
    (void)sends(h);
    if (h.sent[0].back().seg.sequence.v == una + 2000)
      break;
    h.now = h.now + milliseconds(1);
    ack(h, una, {{una + 3000, una + 4000}});
  }
  CHECK_EQ(h.sent[0].back().seg.sequence.v, una + 2000); // recovery's copy
  h.now = h.now + milliseconds(1);
  ack(h, una + 4000, {{una + 2000, una + 3000}});
  h.now = h.now + milliseconds(10);
  in_flight(h, 1000);
  h.now = h.now + milliseconds(10);
  ack(h, una + 5000);
  CHECK_EQ(window(h).ns, quarter.ns);
}

TEST_CASE("tcp: RACK: a late segment it resent counts as reordering seen: then SACKed "
          "segments and duplicate ACKs start no recovery before the window is over") {
  for (int proven = 0; proven < 2; ++proven) {
    late_harness h;
    // What recovery resent came once, or twice in all.
    const block again = resent_in_vain(h, 10);
    if (proven)
      ack(h, acked(h), {again});
    const std::uint32_t una = acked(h);
    in_flight(h, 5000);
    h.now = h.now + milliseconds(10);
    for (std::uint32_t n = 2; n <= 5; ++n)
      ack(h, una, {{una + 1000, una + n * 1000}});
    CHECK_EQ(h.c[0].stats().fast_retransmits, proven ? 1u : 2u);
    if (!proven)
      continue;
    CHECK_EQ((h.c[0].next_deadline() - h.now).ns, 2 * quarter.ns);
    expire(h);
    CHECK_EQ(h.c[0].stats().fast_retransmits, 2u);
    CHECK_EQ(h.c[0].stats().rack_recoveries, 1u);
  }
}

TEST_CASE("tcp: RACK: with reordering seen, a segment the log has forgotten is still lost "
          "by the count of SACKed segments") {
  tcp::config cfg = rack_config();
  cfg.initial_window = 60;
  harness h(cfg, cfg, 8192, 65535, 65535);
  h.connect();
  swapped(h);
  // Every other one of 34 segments is SACKed: 17 holes, one more than the log holds, and no
  // two of its records adjoin.
  const std::uint32_t una = acked(h);
  in_flight(h, 34000);
  h.now = h.now + milliseconds(10);
  for (std::uint32_t i = 33; i < 34; i -= 2)
    ack(h, una, {{una + i * 1000, una + (i + 1) * 1000}});
  CHECK_EQ(h.c[0].stats().fast_retransmits, 0u); // the log has the first: it may be late
  in_flight(h, 1000); // takes the oldest record's place, the first hole's
  ack(h, una, {{una + 1000, una + 2000}});
  CHECK_EQ(h.c[0].stats().fast_retransmits, 1u);
  CHECK_EQ(h.c[0].stats().rack_recoveries, 0u);
}

TEST_CASE("tcp: RACK: while it waits for a late segment, each SACKed segment lets a new one "
          "out, and recovery then opens the window by them all") {
  late_harness h;
  swapped(h);
  // Three more segments are written than the congestion window takes.
  const std::uint32_t una = acked(h);
  const std::uint32_t flight = h.c[0].cwnd() / 1000;
  REQUIRE(flight >= 10u);
  REQUIRE(h.c[0].write(pattern((flight + 3) * 1000, 3)) == (flight + 3) * 1000);
  CHECK_EQ(sends(h).size(), flight);
  h.now = h.now + milliseconds(10);
  ack(h, una, {{una + 1000, una + 2000}});
  CHECK_EQ(sends(h).size(), 1u); // as many as were SACKed
  ack(h, una, {{una + 1000, una + flight * 1000}});
  CHECK_EQ(sends(h).size(), 2u); // all there is
  CHECK_EQ(h.c[0].stats().fast_retransmits, 0u);
  // The late segment and the three are out when recovery cuts the window. The late one
  // goes again, and new segments fill what is left of it.
  expire(h);
  CHECK_EQ(h.c[0].stats().fast_retransmits, 1u);
  REQUIRE(h.c[0].write(pattern(15000, 4)) == 15000u);
  const auto after = sends(h);
  REQUIRE(!after.empty());
  CHECK_EQ(after[0].seg.sequence.v, una);
  CHECK_EQ(after.size() - 1 + 4, h.c[0].congestion().ssthresh() / 1000);
}

TEST_CASE("tcp: RACK: a peer that reports D-SACKs for ever delays recovery by less than one "
          "SRTT; the tail loss probe and the timeout come as before") {
  duration recovery[2];
  for (int hostile = 0; hostile < 2; ++hostile) {
    late_harness h;
    const block a = resent_in_vain(h);
    for (int i = 0; i < 300; ++i) {
      if (hostile)
        ack(h, acked(h), {a});
      (void)window(h);
    }
    const instant start = h.now;
    const std::uint32_t una = acked(h);
    in_flight(h, 5000);
    h.now = h.now + milliseconds(10);
    ack(h, una, {{una + 1000, una + 3000}});
    expire(h);
    CHECK_EQ(h.c[0].stats().fast_retransmits, 2u);
    recovery[hostile] = h.now - start;
    (void)sends(h);
    ack(h, una + 5000);
    const instant tail = h.now;
    in_flight(h, 2000);
    const duration srtt = h.c[0].stats().srtt, rto = h.c[0].stats().rto;
    expire(h);
    CHECK_EQ(sends(h).size(), 1u);
    CHECK_EQ(h.c[0].stats().tlp_probes, 1u);
    CHECK_EQ((h.now - tail).ns, 2 * srtt.ns);
    expire(h);
    CHECK_EQ(h.c[0].stats().timeouts, 1u);
    CHECK_EQ((h.now - tail).ns, 2 * srtt.ns + rto.ns);
  }
  CHECK_EQ(recovery[0].ns, (milliseconds(10) + quarter).ns);
  CHECK_EQ(recovery[1].ns, milliseconds(20).ns); // a round trip and SRTT
}

TEST_CASE("tcp: RACK: a path that loses nothing and holds a segment back now and then costs "
          "few retransmissions, and one that also loses needs no timeout") {
  for (const double loss : {0.0, 0.01}) {
    harness h(rack_config(), rack_config(), 65535, 65535, 65536);
    h.connect();
    h.w.reorder = 0.01; // by 3 ms, past a quarter of the round trip
    h.w.loss = loss;
    const instant start = h.now;
    const auto data = pattern(2u << 20, 5);
    std::vector<std::byte> got;
    REQUIRE(transfer(h, 0, data, got));
    CHECK(got == data);
    const auto& s = h.c[0].stats();
    std::printf("tcp_test: 2 MiB, 1%% late, %.0f%% lost: %lld ms, %llu resent, %llu dropped\n",
                loss * 100, static_cast<long long>((h.now - start).ns / 1'000'000),
                static_cast<unsigned long long>(s.retransmissions),
                static_cast<unsigned long long>(h.w.dropped));
    CHECK_EQ(s.timeouts, 0u);
    CHECK(s.retransmissions <= h.w.dropped + 40);
  }
}
#endif
