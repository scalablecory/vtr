// tcp_test: how a connection ends. Keep-alive in every state, half-closed ones included,
// and no timer left once a connection is closed or in TIME-WAIT. The scaffolding and the
// list of files are in tcp_test.hpp.
#include "tcp_test.hpp"

namespace {
constexpr std::uint8_t ACK = tcp::flag::ack, RST = tcp::flag::rst, FIN = tcp::flag::fin;

// Everything the default build has on, with timers short enough for a test.
tcp::config full_config() {
  tcp::config c{};
  c.mss = 1000;
  return c;
}
tcp::config probing_config() {
  tcp::config c = full_config();
  c.keepalive = true;
  c.keepalive_idle = seconds(10);
  c.keepalive_interval = seconds(1);
  c.keepalive_probes = 3;
  return c;
}

// Fires side 0's timers until `end` and counts its segments with exactly `flags`.
std::size_t count_until(harness& h, instant end, std::uint8_t flags) {
  std::size_t n = 0;
  while (h.c[0].next_deadline() <= end) {
    h.now = h.c[0].next_deadline();
    h.c[0].on_timer(h.now);
    while (const auto o = h.c[0].next_output(h.now))
      n += o->seg.flags == flags ? 1u : 0u;
  }
  h.now = end;
  return n;
}
bool in_state(const harness& h, tcp::state a, tcp::state b) {
  return h.c[0].current() == a && h.c[1].current() == b;
}

// What an ended connection still sends: at most one reset, and then nothing, ever.
std::size_t resets_left(harness& h) {
  std::size_t resets = 0;
  while (const auto o = h.c[0].next_output(h.now)) {
    CHECK(o->seg.has(RST));
    ++resets;
  }
  CHECK(h.c[0].next_deadline() == instant::max());
  h.now = h.now + seconds(100'000);
  h.c[0].on_timer(h.now);
  CHECK(!h.c[0].next_output(h.now).has_value());
  CHECK(h.c[0].next_deadline() == instant::max());
  return resets;
}
} // namespace

// --- keep-alive after a FIN (RFC 9293 3.8.4) ---------------------------------------------

TEST_CASE("tcp: keep-alive probes a live peer in FIN-WAIT-2 and keeps it") {
  harness h(probing_config(), full_config());
  h.connect();
  h.c[0].shutdown_write();
  REQUIRE(h.run_until([&] { return in_state(h, tcp::state::fin_wait_2, tcp::state::close_wait); }));
  const instant start = h.now;
  REQUIRE(h.run_until([&] { return h.now >= start + seconds(100); }));
  CHECK(h.c[0].current() == tcp::state::fin_wait_2);
  CHECK(!h.c[0].error().has_value());
  CHECK(h.c[0].stats().keepalive_probes >= 9u); // one in each idle time, each answered
  CHECK(h.c[0].stats().keepalive_probes <= 10u);
  // The half that is open still works, and the connection ends as it should.
  h.c[1].write(pattern(10, 3));
  h.c[1].shutdown_write();
  REQUIRE(h.run_until([&] { return h.c[0].eof(); }));
  CHECK_EQ(h.c[0].readable_bytes(), 10u);
  CHECK(h.c[0].current() == tcp::state::time_wait);
}

TEST_CASE("tcp: keep-alive probes a live peer in CLOSE-WAIT and keeps it") {
  harness h(probing_config(), full_config());
  h.connect();
  h.c[1].shutdown_write();
  REQUIRE(h.run_until([&] { return in_state(h, tcp::state::close_wait, tcp::state::fin_wait_2); }));
  const instant start = h.now;
  REQUIRE(h.run_until([&] { return h.now >= start + seconds(100); }));
  CHECK(h.c[0].current() == tcp::state::close_wait);
  CHECK(h.c[0].stats().keepalive_probes >= 9u);
}

TEST_CASE("tcp: keep-alive gives up a dead peer in FIN-WAIT-2 after the probes it sent") {
  harness h(probing_config(), full_config());
  h.connect();
  h.c[0].shutdown_write();
  REQUIRE(h.run_until([&] { return in_state(h, tcp::state::fin_wait_2, tcp::state::close_wait); }));
  const std::size_t probes = count_until(h, h.now + seconds(12), ACK); // 10, 11 and 12 s
  CHECK_EQ(probes, 3u);
  CHECK(!h.c[0].finished());
  CHECK_EQ(count_until(h, h.now + seconds(1), RST | ACK), 1u);
  CHECK(h.c[0].error() == io::error::timed_out);
  CHECK_EQ(h.c[0].stats().keepalive_probes, 3u);
}

TEST_CASE("tcp: with data or a FIN outstanding, keep-alive neither probes nor counts") {
  // FIN-WAIT-1, CLOSING and LAST-ACK (our FIN unanswered), and ESTABLISHED with data: the
  // retransmission timer decides, which takes far longer than three probes would.
  for (const int kind : {0, 1, 2, 3}) {
    auto cfg = probing_config();
    cfg.keepalive_idle = seconds(1);
    harness h(cfg, full_config());
    h.connect();
    if (kind == 0) { // ESTABLISHED
      h.c[0].write(pattern(100, 1));
    } else if (kind == 1) { // FIN-WAIT-1
      h.c[0].shutdown_write();
    } else if (kind == 2) { // CLOSING: both FINs cross, and the ACK of ours is lost
      h.c[0].shutdown_write();
      h.flush(0);
      h.w.on_way.clear();
      tcp::segment fin;
      fin.flags = FIN | ACK;
      fin.sequence = tcp::seq{5001};
      fin.acknowledgment = tcp::seq{1001};
      fin.window = 8192;
#if VTR_TCP_TIMESTAMPS
      fin.has_ts = h.last[1].has_ts;
      fin.tsval = h.last[1].tsval;
      fin.tsecr = h.last[1].tsecr;
#endif
      h.c[0].on_segment(fin, h.now);
      REQUIRE(h.c[0].current() == tcp::state::closing);
    } else { // LAST-ACK
      h.c[1].shutdown_write();
      REQUIRE(h.run_until([&] { return h.c[0].current() == tcp::state::close_wait; }));
      h.c[0].shutdown_write();
      REQUIRE(h.c[0].current() == tcp::state::last_ack);
    }
    (void)count_until(h, h.now + seconds(60), ACK);
    CHECK_EQ(h.c[0].stats().keepalive_probes, 0u);
    CHECK(!h.c[0].finished());
  }
}

TEST_CASE("tcp: with a closed window, a FIN that waits is the persist timer's") {
  auto cfg = probing_config();
  cfg.keepalive_idle = seconds(1);
  harness h(cfg, full_config(), 8192, 2000);
  h.connect();
  const auto d = pattern(6000, 6);
  REQUIRE(h.c[0].write(d) == d.size());
  h.c[0].shutdown_write();
  REQUIRE(h.run_until([&] { return h.c[0].send_window() == 0 && h.w.on_way.empty(); }));
  const instant start = h.now;
  REQUIRE(h.run_until([&] { return h.now >= start + seconds(300); }));
  CHECK(h.c[0].current() == tcp::state::fin_wait_1); // the peer answers each window probe
  CHECK_EQ(h.c[0].stats().keepalive_probes, 0u);
}

TEST_CASE("tcp: a keep-alive probe the device refuses is not counted") {
  harness h(probing_config(), full_config());
  h.connect();
  for (int i = 0; i < 20; ++i) { // refused each time
    h.now = std::max(h.now, h.c[0].next_deadline());
    h.c[0].on_timer(h.now);
    const auto o = h.c[0].next_output(h.now);
    REQUIRE(o.has_value());
    h.c[0].not_sent(*o);
  }
  CHECK(!h.c[0].finished());
}

TEST_CASE("tcp: an idle connection with keep-alive whose device is broken for good ends") {
  harness h(probing_config(), full_config());
  h.connect();
  unsigned expiries = 0;
  for (; !h.c[0].finished() && expiries < 20; ++expiries) {
    h.now = std::max(h.now, h.c[0].next_deadline());
    h.c[0].on_timer(h.now);
    if (const auto o = h.c[0].next_output(h.now))
      h.c[0].not_sent(*o, true);
  }
  CHECK_EQ(expiries, probing_config().keepalive_probes + 1); // as if each was lost on its way
  CHECK(h.c[0].error() == io::error::timed_out);
}

TEST_CASE("tcp: data written after an unanswered probe has its retransmissions") {
  harness h(probing_config(), full_config());
  h.connect();
  CHECK_EQ(count_until(h, h.now + seconds(12), ACK), 3u); // the next expiry would give up
  h.c[0].write(pattern(100, 1));
  while (h.c[0].next_output(h.now)) {
  }
  (void)count_until(h, h.now + seconds(30), ACK);
  CHECK(!h.c[0].finished());
  CHECK(h.c[0].stats().timeouts >= 2u);
}

TEST_CASE("tcp: a closed window with nothing left to send needs no window probes") {
  // The peer accepts everything, the last byte as a window probe, and its window stays
  // closed. Then it says nothing, for longer than any count of unanswered probes lasts:
  // in ESTABLISHED, and with our FIN taken too (as a probe), in FIN-WAIT-2.
  for (const bool fin : {false, true}) {
    harness h(test_config(), test_config(), 8192, 2000);
    close_window(h);
    const auto accept = [&] { // what one probe carried
      const tcp::outgoing o = next_probe(h);
      const std::uint32_t taken = o.seg.length() + static_cast<std::uint32_t>(o.payload_length);
      peer_ack(h, o.seg.sequence + taken, 0);
    };
    while (h.c[0].unsent_or_unacked() > 0)
      accept();
    if (fin) {
      h.c[0].shutdown_write();
      CHECK(!h.c[0].next_output(h.now).has_value());
      accept();
      REQUIRE(h.c[0].current() == tcp::state::fin_wait_2);
    }
    for (int i = 0; i < 100 && h.c[0].next_deadline() != instant::max(); ++i) {
      h.now = h.c[0].next_deadline();
      h.c[0].on_timer(h.now);
      CHECK(!h.c[0].next_output(h.now).has_value());
    }
    CHECK(h.c[0].next_deadline() == instant::max());
    CHECK(!h.c[0].finished());
    CHECK_EQ(h.c[0].probes_unanswered(), 0u);
  }
}

// --- no timer outlives its connection ----------------------------------------------------

namespace {
// Brings side 0 into a state with some of its timers set.
void prepare(harness& h, int kind) {
  h.connect();
  const auto data = pattern(6000, 2);
  switch (kind) {
  case 0: // the retransmission timer and the tail loss probe
    h.c[0].write(data);
    while (h.c[0].next_output(h.now)) {
    }
    break;
  case 1: // a delayed ACK
    h.c[1].write(pattern(10, 1));
    REQUIRE(h.run_until([&] { return h.c[0].readable_bytes() == 10; }));
    break;
  case 2: { // data out, with an RTT measured: the probe two round trips from now
    h.c[0].write(pattern(1000, 1));
    REQUIRE(h.run_until([&] { return h.c[0].unsent_or_unacked() == 0; }));
    h.c[0].write(data);
    h.flush(0);
    break;
  }
  case 3: // the persist timer
    h.c[0].write(pattern(8000, 1));
    REQUIRE(h.run_until([&] { return h.c[0].send_window() == 0 && h.w.on_way.empty(); }));
    h.c[0].write(data);
    h.flush(0);
    break;
  case 4: // a segment lost: the reordering timer, or recovery
    h.w.drop_nth = h.w.sent_data + 2;
    h.c[0].write(data);
    REQUIRE(h.run_until([&] { return h.c[1].readable_bytes() >= 1000; }));
    REQUIRE(h.step());
    REQUIRE(h.step());
    break;
  case 5: // FIN-WAIT-1
    h.c[0].shutdown_write();
    h.flush(0);
    break;
  case 6: // CLOSE-WAIT with data out
    h.c[1].shutdown_write();
    REQUIRE(h.run_until([&] { return h.c[0].current() == tcp::state::close_wait; }));
    h.c[0].write(data);
    h.flush(0);
    break;
  case 7: // FIN-WAIT-2, orphaned: its time limit
    h.c[0].shutdown_write();
    REQUIRE(h.run_until([&] { return h.c[0].current() == tcp::state::fin_wait_2; }));
    h.c[0].orphan(h.now);
    break;
  default: // idle, keep-alive alone
    break;
  }
}
constexpr int kinds = 9;
harness small_peer() { // its window closes after 2000 bytes
  return harness(probing_config(), full_config(), 8192, 2000, 16384);
}
} // namespace

TEST_CASE("tcp: abort sends one reset and leaves no timer, whatever was set") {
  for (int kind = 0; kind < kinds; ++kind) {
    harness h = small_peer();
    prepare(h, kind);
    h.c[0].abort();
    CHECK_EQ(resets_left(h), 1u);
    CHECK(h.c[0].error() == io::error::connection_aborted);
  }
}

TEST_CASE("tcp: abort leaves no timer at any moment of a transfer that lost a segment") {
  // Among them the moments at which the reordering timer runs.
  bool ended = false;
  for (int steps = 0; !ended; ++steps) {
    REQUIRE(steps < 200);
    harness h(full_config(), full_config());
    h.connect();
    h.w.drop_nth = h.w.sent_data + 2;
    h.c[0].write(pattern(6000, 2));
    for (int i = 0; i < steps; ++i)
      REQUIRE(h.step());
    ended = h.c[0].unsent_or_unacked() == 0;
    h.c[0].abort();
    CHECK_EQ(resets_left(h), 1u);
  }
}

TEST_CASE("tcp: a second abort neither adds a reset nor takes back the first") {
  harness h(full_config(), full_config());
  prepare(h, 0);
  h.c[0].abort();
  h.c[0].abort();
  CHECK_EQ(resets_left(h), 1u);
  // Nor does an abort after a timeout whose reset has not gone yet.
  auto cfg = probing_config();
  cfg.max_retransmissions = 1;
  harness slow(cfg, full_config());
  prepare(slow, 0);
  while (!slow.c[0].finished()) {
    slow.now = slow.c[0].next_deadline();
    slow.c[0].on_timer(slow.now);
    if (!slow.c[0].finished())
      while (slow.c[0].next_output(slow.now)) {
      }
  }
  slow.c[0].abort();
  CHECK(slow.c[0].error() == io::error::timed_out);
  CHECK_EQ(resets_left(slow), 1u);
}

TEST_CASE("tcp: a reset from the peer leaves no timer, whatever was set") {
  for (int kind = 0; kind < kinds; ++kind) {
    harness h = small_peer();
    prepare(h, kind);
    h.c[1].abort();
    std::optional<tcp::outgoing> rst;
    while (const auto o = h.c[1].next_output(h.now))
      rst = o;
    REQUIRE(rst.has_value());
    CHECK(rst->seg.has(RST));
    h.c[0].on_segment(rst->seg, h.now);
    if (!h.c[0].finished()) // it crossed data of the peer's that is still on its way
      continue;
    CHECK_EQ(resets_left(h), 0u);
  }
}

TEST_CASE("tcp: a silent peer's connection ends with one reset and leaves no timer") {
  for (int kind = 0; kind < kinds; ++kind) {
    harness h = small_peer();
    prepare(h, kind);
    std::size_t resets = 0;
    while (h.c[0].next_deadline() != instant::max()) { // whichever timer gives up
      h.now = h.c[0].next_deadline();
      h.c[0].on_timer(h.now);
      while (const auto o = h.c[0].next_output(h.now))
        resets += o->seg.has(RST) ? 1u : 0u;
    }
    CHECK(h.c[0].finished());
    CHECK_EQ(resets, kind == 7 ? 0u : 1u); // an orphan in FIN-WAIT-2 goes silently
    CHECK_EQ(resets_left(h), 0u);
  }
}

TEST_CASE("tcp: TIME-WAIT has its own timer and no other, however it is entered") {
  // Side 0 closes first (from FIN-WAIT-2), or both at once (from CLOSING), after data.
  for (const bool both : {false, true}) {
    harness h(probing_config(), full_config());
    h.connect();
    h.c[0].write(pattern(5000, 1));
    h.c[1].write(pattern(300, 2));
    h.c[0].shutdown_write();
    if (both) {
      h.c[1].shutdown_write();
    } else {
      REQUIRE(h.run_until([&] { return h.c[1].eof(); }));
      h.c[1].shutdown_write();
    }
    REQUIRE(h.run_until([&] { return h.c[0].current() == tcp::state::time_wait; }));
    const instant entered = h.now;
    h.flush(0);
    CHECK(h.c[0].next_deadline() == entered + seconds(60));
    // A late segment and a keep-alive setting change nothing of that.
    tcp::segment late = h.last[1];
    late.flags = ACK;
    h.c[0].on_segment(late, h.now);
    h.flush(0);
    h.c[0].set_keepalive(true, h.now);
    CHECK(h.c[0].next_deadline() == entered + seconds(60));
    h.now = entered + seconds(60);
    h.c[0].on_timer(h.now);
    CHECK(h.c[0].finished());
    CHECK(!h.c[0].error().has_value());
    CHECK_EQ(resets_left(h), 0u);
  }
}

TEST_CASE("tcp: LAST-ACK acknowledged, and an open that never was, leave no timer") {
  harness h(probing_config(), full_config());
  h.connect();
  h.c[1].shutdown_write();
  REQUIRE(h.run_until([&] { return h.c[0].current() == tcp::state::close_wait; }));
  h.c[0].write(pattern(3000, 1));
  h.c[0].shutdown_write();
  REQUIRE(h.run_until([&] { return h.c[0].finished(); }));
  CHECK_EQ(resets_left(h), 0u);
  // SYN-SENT: shut down, aborted, or refused by an ICMP error; no peer knows of it.
  for (const int how : {0, 1, 2}) {
    harness s(probing_config(), full_config());
    s.c[0].open_active({1000}, s.now, 0);
    s.flush(0);
    if (how == 0)
      s.c[0].shutdown_write();
    else if (how == 1)
      s.c[0].abort();
    else
      CHECK(s.c[0].on_icmp_error(io::error::host_unreachable, true, tcp::seq{1000}));
    CHECK(s.c[0].finished());
    CHECK_EQ(resets_left(s), 0u);
  }
}
