// The TCP state machine in isolation: two connections joined by a simulated wire with
// virtual time, loss and reordering (the full stack is tested in netstack).
//
// Sections, in order (each opens with a "// --- " banner): connection basics, path MTU and
// loss recovery; zero window and the persist timer; resets, silent peers and malformed
// segments; window scaling and timestamps; Nagle, delayed and out-of-order ACKs; urgent
// data, keep-alive and the MSS floor; the retransmission timer; blind injection;
// congestion control and recovery; RFC 9293 MUSTs; zero-copy receive and send; RFC 9293
// Appendix B rows; peer behaviour, exchange by exchange; the deviations of decision 0022;
// the phase 7 review. `tools/check.py list "tcp: <words>"` finds a case by name.
#include <vtr/core/panic.hpp>
#include <vtr/tcp/tcp.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <deque>
#include <random>
#include <sys/mman.h>
#include <vector>

using namespace vtr;
using namespace vtr::time;

namespace {
const io::ipv4_address A = io::ipv4_address::from_octets(10, 0, 0, 1),
                       B = io::ipv4_address::from_octets(10, 0, 0, 2);

struct packet {
  instant at;
  int to; // 0 or 1
  std::vector<std::byte> bytes;
};

struct wire {
  std::mt19937_64 rng{7};
  double loss = 0, reorder = 0;
  duration latency = milliseconds(5);
  std::uint32_t drop_nth = 0; // drop the nth data segment (1-based), from side 0
  std::uint32_t sent_data = 0;
  std::size_t max_payload = SIZE_MAX; // larger segments vanish (a path MTU black hole)
  std::size_t largest_delivered = 0;  // payload bytes, since the test last reset it
  std::deque<packet> q;
  std::uint64_t delivered = 0, dropped = 0;
};

// MSS 1000. Timestamps off: the cases that count segments and bytes take whole MSS-sized
// segments; the timestamps cases, and the transfers under loss and reordering, turn them
// on (ts_config).
tcp::config test_config() {
  tcp::config cfg{};
  cfg.mss = 1000;
#if VTR_TCP_TIMESTAMPS
  cfg.timestamps = false;
#endif
  return cfg;
}
[[maybe_unused]] tcp::config ts_config() {
  tcp::config cfg{};
  cfg.mss = 1000;
  return cfg;
}

struct harness {
  std::vector<std::byte> mem;
  tcp::connection c[2];
  wire w;
  instant now{};
  tcp::config cfg = test_config();
  // Segments each side has sent: pure ACKs (no data, no SYN/FIN/RST) and data segments.
  std::uint64_t pure_acks[2]{}, data_segments[2]{};
  std::uint64_t data_fin_segments[2]{}; // data segments that also carried the FIN
  tcp::segment last[2]{};               // the last segment each side sent (payload not kept)

  explicit harness(std::size_t rx0 = 8192, std::size_t rx1 = 8192)
      : harness(test_config(), test_config(), rx0, rx1) {}
  harness(const tcp::config& cfg0, const tcp::config& cfg1, std::size_t rx0 = 8192,
          std::size_t rx1 = 8192, std::size_t tx = 8192, tcp::challenge_limiter* limiter = nullptr)
      : mem(rx0 + rx1 + 2 * tx) {
    c[0].reset({mem.data(), rx0}, {mem.data() + rx0, tx}, cfg0, limiter);
    c[1].reset({mem.data() + rx0 + tx, rx1}, {mem.data() + rx0 + tx + rx1, tx}, cfg1, limiter);
  }
  void flush(int from) {
    while (auto o = c[from].next_output(now)) {
      if (o->payload_length > 0)
        ++data_segments[from];
      if (o->payload_length > 0 && (o->seg.flags & tcp::flag::fin))
        ++data_fin_segments[from];
      else if (o->seg.flags == tcp::flag::ack)
        ++pure_acks[from];
      std::vector<std::byte> buf(tcp::header_length(o->seg) + o->payload_length);
      o->seg.source_port = from == 0 ? 1000 : 80;
      o->seg.destination_port = from == 0 ? 80 : 1000;
      last[from] = o->seg;
      c[from].copy_payload(*o, std::span(buf).subspan(tcp::header_length(o->seg)));
      tcp::write(buf, o->seg, from == 0 ? A : B, from == 0 ? B : A);
      if (from == 0 && o->payload_length > 0 && ++w.sent_data == w.drop_nth) {
        ++w.dropped;
        continue;
      }
      if (std::uniform_real_distribution<>(0, 1)(w.rng) < w.loss ||
          o->payload_length > w.max_payload) {
        ++w.dropped;
        continue;
      }
      w.largest_delivered = std::max(w.largest_delivered, o->payload_length);
      duration lat = w.latency;
      if (std::uniform_real_distribution<>(0, 1)(w.rng) < w.reorder)
        lat = lat + milliseconds(3);
      w.q.push_back({now + lat, 1 - from, std::move(buf)});
    }
  }
  // Advances to the next event (delivery or timer). False if nothing is left.
  bool step() {
    flush(0);
    flush(1);
    instant next = instant::max();
    std::size_t idx = 0;
    for (std::size_t i = 0; i < w.q.size(); ++i)
      if (w.q[i].at < next) {
        next = w.q[i].at;
        idx = i;
      }
    instant timer = std::min(c[0].next_deadline(), c[1].next_deadline());
    if (next == instant::max() && timer == instant::max())
      return false;
    if (timer < next) {
      now = timer;
      c[0].on_timer(now);
      c[1].on_timer(now);
      return true;
    }
    now = next;
    packet p = std::move(w.q[idx]);
    w.q.erase(w.q.begin() + static_cast<std::ptrdiff_t>(idx));
    auto s = tcp::parse(p.bytes, p.to == 1 ? A : B, p.to == 1 ? B : A, true);
    VTR_ASSERT(s.has_value());
    ++w.delivered;
    c[p.to].on_segment(*s, now);
    return true;
  }
  template <class F>
  bool run_until(F&& cond, int max_steps = 200000) {
    for (int i = 0; i < max_steps; ++i) {
      if (cond())
        return true;
      if (!step())
        return cond();
    }
    return false;
  }
  void connect(std::uint32_t iss0 = 1000, std::uint32_t iss1 = 5000) {
    c[0].open_active({iss0}, now);
    flush(0);
    // Deliver the SYN to a "listener": open_passive on side 1.
    packet p = std::move(w.q.front());
    w.q.pop_front();
    now = p.at;
    auto syn = tcp::parse(p.bytes, A, B, true);
    VTR_ASSERT(syn && syn->has(tcp::flag::syn));
    c[1].open_passive(*syn, {iss1}, now);
    VTR_ASSERT(run_until([&] {
      return c[0].current() == tcp::state::established && c[1].current() == tcp::state::established;
    }));
  }
};

std::vector<std::byte> pattern(std::size_t n, unsigned seed) {
  std::vector<std::byte> v(n);
  for (std::size_t i = 0; i < n; ++i)
    v[i] = std::byte(static_cast<std::uint8_t>((i * 131 + seed) >> 3));
  return v;
}

// Sends `data` from side `from` and reads it on the other side.
bool transfer(harness& h, int from, const std::vector<std::byte>& data,
              std::vector<std::byte>& got) {
  std::size_t sent = 0;
  std::byte buf[700];
  return h.run_until([&] {
    if (sent < data.size())
      sent += h.c[from].write(std::span(data).subspan(sent));
    std::size_t n;
    while ((n = h.c[1 - from].read(buf)) > 0)
      got.insert(got.end(), buf, buf + n);
    return got.size() >= data.size() || h.c[from].error() || h.c[1 - from].error();
  });
}
} // namespace

// --- connection basics, path MTU and loss recovery ---------------------------------------

TEST_CASE("tcp: sequence comparison wraps") {
  tcp::seq a{0xfffffff0u}, b{0x10};
  CHECK(a < b);
  CHECK(b > a);
  CHECK_EQ(b - a, 0x20);
  CHECK(tcp::in_range(tcp::seq{2}, a, b));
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

TEST_CASE("tcp: random loss and reordering still deliver every byte in order") {
  // Seeds 7 to 12 with timestamps: PAWS must not take reordered segments (each carries a
  // TSval no older than the ones the receiver has acknowledged past) for old duplicates.
  for (std::uint64_t seed = 1; seed <= (tcp::has_timestamps ? 12u : 6u); ++seed) {
#if VTR_TCP_TIMESTAMPS
    harness h(seed > 6 ? ts_config() : test_config(), seed > 6 ? ts_config() : test_config());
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

namespace {
// Side 1 (a 2000-byte receive buffer, never read) closes its window with nothing in
// flight; side 0 then answers only to the scripted ACKs below. Returns side 0's next
// window probe, taken at the expiry of its persist timer.
tcp::outgoing next_probe(harness& h) {
  const instant t = h.c[0].next_deadline();
  VTR_ASSERT(t != instant::max());
  h.now = t;
  h.c[0].on_timer(t);
  auto o = h.c[0].next_output(t);
  VTR_ASSERT(o.has_value());
  return *o;
}
void close_window(harness& h) {
  h.connect();
  static const auto d = pattern(6000, 6);
  VTR_ASSERT(h.c[0].write(d) == d.size());
  VTR_ASSERT(h.run_until([&] { return h.c[0].send_window() == 0 && h.w.q.empty(); }));
  VTR_ASSERT(!h.c[0].next_output(h.now).has_value());
}
// Side 1's ACK of `ack` with window field `window`.
void peer_ack(harness& h, tcp::seq ack, std::uint16_t window) {
  tcp::segment s = h.last[1];
  s.sequence = s.sequence + s.length(); // side 1's SND.NXT (its last may be the SYN-ACK)
  s.flags = tcp::flag::ack;
  s.payload = {};
  s.mss = 0;
  s.wscale = -1;
  s.acknowledgment = ack;
  s.window = window;
  h.c[0].on_segment(s, h.now);
}
} // namespace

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

// --- window scaling and timestamps (RFC 7323) --------------------------------------------

TEST_CASE("tcp: SYN windows are not scaled; later windows are, both ways (RFC 7323 2.2, 2.3)") {
  harness h(test_config(), test_config(), 262144, 262144, 262144);
  h.c[0].open_active({1000}, h.now);
  h.flush(0);
  REQUIRE(h.w.q.size() == 1u);
  auto syn = tcp::parse(h.w.q.front().bytes, A, B, true);
  REQUIRE(syn.has_value());
  CHECK_EQ(syn->window, 65535u); // 256 KiB of room, unscaled, so capped
  CHECK_EQ(syn->wscale, 3);
  h.w.q.clear();
  h.c[1].open_passive(*syn, {5000}, h.now);
  h.flush(1);
  REQUIRE(h.w.q.size() == 1u);
  auto synack = tcp::parse(h.w.q.front().bytes, B, A, true);
  REQUIRE(synack.has_value());
  CHECK_EQ(synack->window, 65535u);
  CHECK_EQ(synack->wscale, 3);
  REQUIRE(h.run_until([&] {
    return h.c[0].current() == tcp::state::established &&
           h.c[1].current() == tcp::state::established;
  }));
  const auto d = pattern(10, 21);
  h.c[0].write(d);
  REQUIRE(h.run_until([&] { return h.c[0].unsent_or_unacked() == 0; }));
  // Side 1's ACK: free space 262134 shifted right by 3 (outgoing, 2.3)...
  CHECK_EQ(h.last[1].window, 262134u >> 3);
  // ...and side 0 shifts it back left (incoming, 2.3).
  CHECK_EQ(h.c[0].send_window(), (262134u >> 3) << 3);
}

TEST_CASE("tcp: the shift we offer stops at 14 however large the buffer (RFC 7323 2.3)") {
  // 2 GiB of receive buffer would want shift 15; the mapping is reserved, never touched.
  constexpr std::size_t big = std::size_t{1} << 31;
  void* m = mmap(nullptr, big + 8192, PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  REQUIRE(m != MAP_FAILED);
  auto* p = static_cast<std::byte*>(m);
  {
    tcp::connection c;
    c.reset({p, big}, {p + big, 8192}, test_config());
    c.open_active({1000}, instant{});
    auto syn = c.next_output(instant{});
    CHECK(syn.has_value() && syn->seg.wscale == 14); // used once the SYN-ACK agrees
  }
  munmap(m, big + 8192);
}

TEST_CASE(
    "tcp: data up to the exact window edge is taken, past the rounded-down one (RFC 7323 2.4)") {
  harness h(test_config(), test_config(), 262144, 262144, 262144);
  h.connect(); // shift 3 both ways
  const auto ten = pattern(10, 22);
  h.c[0].write(ten);
  REQUIRE(h.run_until([&] { return h.c[0].unsent_or_unacked() == 0; }));
  // 262134 bytes free; the ACK advertised 262134 >> 3 << 3 = 262128.
  REQUIRE(h.last[1].window == 262134u >> 3);
  std::byte one[1]{};
  h.c[0].write(std::span(one));
  auto out = h.c[0].next_output(h.now);
  REQUIRE(out.has_value());
  const tcp::segment tmpl = out->seg; // at side 1's RCV.NXT
  const auto d = pattern(262134, 23);
  auto deliver = [&](std::uint32_t from, std::uint32_t n) {
    tcp::segment s = tmpl;
    s.sequence = tmpl.sequence + from;
    s.payload = std::span(d).subspan(from, n);
    h.c[1].on_segment(s, h.now);
  };
  deliver(262128, 6); // past the advertised edge, inside the exact one
  deliver(262134, 1); // past the exact edge: not taken
  deliver(0, 262128); // the hole
  CHECK_EQ(h.c[1].readable_bytes(), 10u + 262134u);
}

TEST_CASE("tcp: a Timestamps option on a connection that did not negotiate it is ignored") {
  // RFC 7323 3.2: a connection without timestamps (the harness turns them off; a build
  // without them never has them) takes a peer's TSopt for nothing.
  harness h;
  h.connect();
  const auto d = pattern(20, 24);
  h.c[0].write(d);
  auto out = h.c[0].next_output(h.now);
  REQUIRE(out.has_value());
  std::vector<std::byte> plain(20 + out->payload_length);
  h.c[0].copy_payload(*out, std::span(plain).subspan(20));
  tcp::write(plain, out->seg, A, B);
  // The same segment with NOP, NOP, TSopt (kind 8, length 10) after the fixed header.
  const std::uint8_t ts[12] = {1, 1, 8, 10, 0, 0, 0, 1, 0, 0, 0, 0};
  std::vector<std::byte> with(plain.size() + 12);
  std::memcpy(with.data(), plain.data(), 20);
  std::memcpy(with.data() + 20, ts, 12);
  std::memcpy(with.data() + 32, plain.data() + 20, plain.size() - 20);
  with[12] = std::byte{8 << 4}; // data offset: 32 bytes
  auto seg = tcp::parse(with, A, B, false);
  REQUIRE(seg.has_value());
  CHECK_EQ(seg->payload.size(), 20u);
  h.c[1].on_segment(*seg, h.now);
  CHECK_EQ(h.c[1].readable_bytes(), 20u);
}

TEST_CASE("tcp: window scaling is used only when both sides offer it") {
  {
    harness h(test_config(), test_config(), 262144, 262144, 262144);
    h.connect();
    // 256 KiB >> 2 is 65536, one more than the field holds: shift 3.
    CHECK_EQ(h.c[0].receive_shift(), 3);
    CHECK_EQ(h.c[1].send_shift(), 3);
    CHECK_EQ(h.c[1].receive_shift(), 3);
    CHECK_EQ(h.c[0].send_shift(), 3);
    auto d = pattern(600000, 9);
    std::vector<std::byte> g;
    REQUIRE(transfer(h, 0, d, g));
    CHECK(g == d);
    CHECK(h.c[1].send_window() > 65535u || h.c[0].send_window() > 65535u);
  }
  {
    auto off = test_config();
    off.window_scaling = false;
    harness h(test_config(), off, 262144, 262144, 8192);
    h.connect();
    CHECK_EQ(h.c[0].receive_shift(), 0);
    CHECK_EQ(h.c[0].send_shift(), 0);
    CHECK_EQ(h.c[1].receive_shift(), 0);
    CHECK(h.c[0].send_window() <= 65535u);
  }
}

// --- timestamps and PAWS (RFC 7323 3 to 5; decision 0042) --------------------------------

#if VTR_TCP_TIMESTAMPS
TEST_CASE("tcp: timestamps are on only when both SYNs carry them, and cost 12 bytes a segment") {
  {
    harness h(ts_config(), ts_config());
    h.connect();
    CHECK(h.c[0].timestamps_on());
    CHECK(h.c[1].timestamps_on());
    CHECK_EQ(h.c[0].peer_mss(), 988); // 1000 less the option (RFC 6691)
    auto d = pattern(20000, 3);
    std::vector<std::byte> g;
    REQUIRE(transfer(h, 0, d, g));
    CHECK(g == d);
    CHECK(h.last[0].has_ts);
    CHECK(h.last[1].has_ts);
    CHECK_EQ(h.w.largest_delivered, 988u);
    CHECK_EQ(tcp::header_length(h.last[0]), 32u);
  }
  for (int side = 0; side < 2; ++side) { // either side without them: off for both
    harness h(side == 0 ? test_config() : ts_config(), side == 1 ? test_config() : ts_config());
    h.connect();
    CHECK(!h.c[0].timestamps_on());
    CHECK(!h.c[1].timestamps_on());
    CHECK_EQ(h.c[0].peer_mss(), 1000);
    auto d = pattern(5000, 4);
    std::vector<std::byte> g;
    REQUIRE(transfer(h, 0, d, g));
    CHECK(!h.last[0].has_ts);
    CHECK(!h.last[1].has_ts);
  }
}

TEST_CASE("tcp: the timestamp clock counts milliseconds from the connection's offset") {
  harness h(ts_config(), ts_config());
  h.now = instant{} + milliseconds(5000);
  h.c[0].open_active({1000}, h.now, 0x12345678u);
  auto syn = h.c[0].next_output(h.now);
  REQUIRE(syn.has_value());
  CHECK(syn->seg.has_ts);
  CHECK_EQ(syn->seg.tsval, 0x12345678u + 5000u);
  CHECK_EQ(syn->seg.tsecr, 0u); // a SYN without ACK echoes nothing
}

namespace {
// A connected pair with timestamps whose side 0 sent 100 bytes, all read: `next` is a
// data segment side 1 would accept next, carrying side 0's latest timestamps.
struct ts_pair {
  harness h{ts_config(), ts_config()};
  tcp::segment next;
  std::byte data[10]{};
  ts_pair() {
    h.connect();
    const auto d = pattern(100, 5);
    std::vector<std::byte> g;
    VTR_ASSERT(transfer(h, 0, d, g));
    VTR_ASSERT(h.run_until([&] { return !h.step(); }) || true);
    next = h.last[0]; // the 100-byte segment (`last` keeps no payload)
    VTR_ASSERT(next.has_ts && h.c[1].readable_bytes() == 0 && h.data_segments[0] == 1);
    next.sequence = next.sequence + 100;
    next.flags = tcp::flag::ack | tcp::flag::psh;
    next.payload = std::span(data);
    next.source_port = 1000;
    next.destination_port = 80;
  }
  // Delivers `s` to side 1: whether its bytes were accepted, and whether side 1 then
  // has a segment to send (an ACK).
  std::pair<bool, bool> deliver(const tcp::segment& s) {
    const auto before = h.c[1].readable_bytes();
    h.c[1].on_segment(s, h.now);
    const bool took = h.c[1].readable_bytes() > before;
    const bool answers = h.c[1].next_output(h.now).has_value();
    return {took, answers};
  }
};
} // namespace

TEST_CASE("tcp: PAWS drops a segment older than TS.Recent and answers it with an ACK") {
  ts_pair p;
  auto old = p.next;
  old.tsval = p.next.tsval - 1; // in the window, but from before the last one accepted
  const auto [took, answers] = p.deliver(old);
  CHECK(!took);
  CHECK(answers);
  CHECK_EQ(p.h.c[1].stats().paws_rejected, 1u);
  CHECK(p.deliver(p.next).first); // the same bytes with a current timestamp: accepted
  // A RST is processed without the timestamps check (RFC 7323 5.3).
  auto rst = p.next;
  rst.flags = tcp::flag::rst;
  rst.payload = {};
  rst.sequence = p.next.sequence + 10;
  rst.tsval = p.next.tsval - 100;
  p.h.c[1].on_segment(rst, p.h.now);
  CHECK(p.h.c[1].current() == tcp::state::closed);
}

TEST_CASE("tcp: PAWS forgets a TS.Recent more than 24 days old") {
  ts_pair p;
  auto old = p.next;
  old.tsval = p.next.tsval - 1000;
  p.h.now = p.h.now + seconds(25LL * 24 * 3600); // idle 25 days (no keep-alive)
  CHECK(p.deliver(old).first);
  CHECK_EQ(p.h.c[1].stats().paws_rejected, 0u);
}

TEST_CASE("tcp: once negotiated, a segment without timestamps is dropped silently") {
  ts_pair p;
  auto bare = p.next;
  bare.has_ts = false;
  const auto [took, answers] = p.deliver(bare);
  CHECK(!took);
  CHECK(!answers);
  CHECK_EQ(p.h.c[1].stats().ts_missing, 1u);
}

TEST_CASE("tcp: TS.Recent follows the segment the last ACK sent covers") {
  ts_pair p;
  // A later segment with a higher TSval is accepted and its TSval is echoed next.
  auto s = p.next;
  s.tsval = p.next.tsval + 7;
  p.h.c[1].on_segment(s, p.h.now);
  auto ack = p.h.c[1].next_output(p.h.now);
  if (!ack) { // a delayed ACK: let its timer run
    p.h.now = p.h.c[1].next_deadline();
    p.h.c[1].on_timer(p.h.now);
    ack = p.h.c[1].next_output(p.h.now);
  }
  REQUIRE(ack.has_value());
  CHECK_EQ(ack->seg.tsecr, p.next.tsval + 7);
  // A segment beyond Last.ACK.sent (out of order) does not move TS.Recent.
  auto ahead = p.next;
  ahead.sequence = p.next.sequence + 500;
  ahead.tsval = p.next.tsval + 50;
  p.h.c[1].on_segment(ahead, p.h.now);
  auto dup = p.h.c[1].next_output(p.h.now);
  REQUIRE(dup.has_value());
  CHECK_EQ(dup->seg.tsecr, p.next.tsval + 7);
}

TEST_CASE("tcp: with timestamps, the ACK of a retransmission gives an RTT sample") {
  // The handshake measures 10 ms; the path then slows to 200 ms each way and the first
  // data segment is lost. Karn's rule leaves the retransmission untimed; the echoed
  // timestamp still measures it, so SRTT moves toward 400 ms.
  auto srtt_after = [](bool ts) {
    harness h(ts ? ts_config() : test_config(), ts ? ts_config() : test_config());
    h.w.latency = milliseconds(5);
    h.connect();
    h.w.latency = milliseconds(200);
    h.w.drop_nth = 1;
    auto d = pattern(500, 6);
    std::vector<std::byte> g;
    VTR_ASSERT(transfer(h, 0, d, g));
    VTR_ASSERT(h.run_until([&] { return h.c[0].unsent_or_unacked() == 0; }));
    VTR_ASSERT(h.c[0].stats().timeouts >= 1); // the 200 ms RTO is below the new RTT
    return h.c[0].stats().srtt;
  };
  const duration off = srtt_after(false), on = srtt_after(true);
  std::printf("SRTT after a lost first segment: %lld ms without timestamps, %lld with\n",
              static_cast<long long>(off.ns / 1'000'000),
              static_cast<long long>(on.ns / 1'000'000));
  CHECK(off < milliseconds(20));
  CHECK(on > milliseconds(40));
}

TEST_CASE("tcp: a window above 64 KiB off-link needs timestamps") {
  for (const bool ts : {false, true}) {
    auto far = ts_config();
    far.scaled_window_needs_timestamps = true;
    auto peer = ts ? ts_config() : test_config();
    harness h(peer, far, 262144, 262144, 262144);
    h.connect();
    CHECK_EQ(h.c[1].receive_shift(), 3); // the shift is negotiated either way
    auto d = pattern(300000, 8);
    std::vector<std::byte> g;
    REQUIRE(transfer(h, 0, d, g));
    CHECK(g == d);
    if (ts)
      CHECK(h.c[0].send_window() > 65535u);
    else
      CHECK(h.c[0].send_window() <= 65535u);
  }
}
#endif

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
  // under netem 'delay 20ms 5ms' stalled for minutes).
  harness h;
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
    h.c[0].open_active({1000}, h.now);
    h.flush(0);
    h.w.q.clear();
    h.now = h.c[0].next_deadline(); // 1 s: the SYN is retransmitted
    h.c[0].on_timer(h.now);
    h.flush(0);
    REQUIRE(h.w.q.size() == 1u);
    packet p = std::move(h.w.q.front());
    h.w.q.pop_front();
    h.now = p.at;
    auto syn = tcp::parse(p.bytes, A, B, true);
    REQUIRE(syn.has_value());
    h.c[1].open_passive(*syn, {5000}, h.now);
    REQUIRE(h.run_until([&] { return h.c[0].current() == tcp::state::established; }));
    CHECK(h.c[0].stats().rto == seconds(3)); // not the backed-off 2 s, and no RTT sample
  }
  {
    harness h; // the first SYN-ACK is lost
    h.c[0].open_active({1000}, h.now);
    h.flush(0);
    packet p = std::move(h.w.q.front());
    h.w.q.pop_front();
    h.now = p.at;
    auto syn = tcp::parse(p.bytes, A, B, true);
    REQUIRE(syn.has_value());
    h.c[1].open_passive(*syn, {5000}, h.now);
    h.flush(1);
    h.w.q.clear();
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
    h.c[0].open_active({1000}, h.now);
    h.flush(0);
    h.w.q.clear();
    h.now = h.c[0].next_deadline();
    h.c[0].on_timer(h.now);
    h.flush(0);
    packet p = std::move(h.w.q.front());
    h.w.q.pop_front();
    h.now = p.at;
    auto syn = tcp::parse(p.bytes, A, B, true);
    REQUIRE(syn.has_value());
    h.c[1].open_passive(*syn, {5000}, h.now);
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
  REQUIRE(h.w.q.size() == 5u);
  std::vector<packet> held(h.w.q.begin() + 1, h.w.q.begin() + 4); // segments 2 to 4
  h.w.q.clear();
  h.now = h.c[0].next_deadline(); // the RTO: segment 1 and the rest are lost
  h.c[0].on_timer(h.now);
  CHECK_EQ(h.c[0].stats().timeouts, 1u);
  h.flush(0); // segment 1 again, lost too
  h.w.q.clear();
  for (auto& p : held) {
    auto s = tcp::parse(p.bytes, A, B, true);
    REQUIRE(s.has_value());
    h.c[1].on_segment(*s, h.now);
    h.flush(1); // a duplicate ACK for segment 1
  }
  REQUIRE(h.w.q.size() == 3u);
  for (auto& p : h.w.q) {
    auto s = tcp::parse(p.bytes, B, A, true);
    REQUIRE(s.has_value());
    h.c[0].on_segment(*s, h.now);
  }
  h.w.q.clear();
  CHECK_EQ(h.c[0].stats().dup_acks, 3u);
  CHECK_EQ(h.c[0].stats().fast_retransmits, 0u);
}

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
  h.c[0].open_active({1000}, h.now);
  int syns = 0;
  while (h.c[0].current() != tcp::state::closed) {
    h.flush(0);
    syns += static_cast<int>(h.w.q.size());
    h.w.q.clear();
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
  h.c[0].open_active({1000}, h.now);
  h.flush(0);
  packet p = std::move(h.w.q.front());
  h.w.q.pop_front();
  h.now = p.at;
  auto syn = tcp::parse(p.bytes, A, B, true);
  REQUIRE(syn.has_value());
  syn->mss = 1460;
  h.c[1].open_passive(*syn, {5000}, h.now);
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
  h.c[0].open_active({1000}, h.now);
  auto syn_out = h.c[0].next_output(h.now);
  REQUIRE(syn_out.has_value());
  tcp::segment syn = syn_out->seg;
  syn.source_port = 1000;
  syn.destination_port = 80;
  h.c[1].open_passive(syn, {5000}, h.now);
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
  h.c[0].open_active({1000}, h.now);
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
  h.c[0].open_active({1000}, h.now);
  h.c[1].open_active({5000}, h.now); // both send a SYN; each sees the other's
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
    h.c[0].open_active({1000}, h.now);
    h.c[1].open_active({5000}, h.now);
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
  h.c[0].open_active({1000}, h.now);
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
  REQUIRE(!h.w.q.empty());
  packet p = std::move(h.w.q.back());
  h.w.q.pop_back();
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
  REQUIRE(h.w.q.size() == 1u);
  const auto& b = h.w.q.front().bytes;
  // With timestamps (the default where built): NOP, NOP, TS (kind 8, length 10), TSval
  // the offset at time 0, TSecr 0; 40 bytes.
  constexpr std::size_t want_size = tcp::has_timestamps ? 40 : 28;
  REQUIRE(b.size() == want_size);
  CHECK_EQ(std::to_integer<std::size_t>(b[12]) >> 4, want_size / 4); // options end on a word
  const std::uint8_t want[20] = {2, 4, 0x05, 0xb4, 1, 3, 3, 0,       // MSS 1460, NOP, WS 0
                                 1, 1, 8,    10,   1, 2, 3, 4, 0, 0, 0, 0};
  CHECK(std::memcmp(b.data() + 20, want, want_size - 20) == 0);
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
  h.c[0].open_active({1000}, h.now);
  h.flush(0);
  packet p = std::move(h.w.q.front());
  h.w.q.pop_front();
  h.now = p.at;
  auto syn = tcp::parse(p.bytes, A, B, true);
  REQUIRE(syn.has_value());
  syn->mss = 0; // a SYN without the option
  h.c[1].open_passive(*syn, {5000}, h.now);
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

// --- peer behaviour, exchange by exchange ------------------------------------------------

// Peer behaviour: for every exchange the connection starts, a peer that accepts, refuses
// (RST), answers late (after our retransmission), answers twice, or never answers. The
// test plays the peer segment by segment. Our ISS is 1000, the peer's 5000.
// A cell names the test "tcp: peer: <cell> ..."; quoted cells are whole test names.
//
//   exchange        accepts     refuses     late        twice       never
//   active open     active      active      active      active      "an unanswered SYN ..."
//   passive open    passive     passive     passive     passive     passive
//   data            data        data        data        data        "a peer that falls silent"
//   our FIN first   FIN-WAIT    FIN-WAIT    FIN-WAIT    TIME-WAIT   FIN-WAIT, "an orphaned ..."
//   our FIN second  LAST-ACK    LAST-ACK    LAST-ACK    CLOSE-WAIT  LAST-ACK
//   keep-alive      keep-alive  keep-alive  keep-alive  keep-alive  "keep-alive probes ..."
//   window probe    "a probe the peer accepts ...", "probes the peer refuses ...",
//                   "a lost probe ..."
namespace {
const std::byte zeros[65536]{};

struct scripted {
  std::vector<std::byte> mem = std::vector<std::byte>(4 * 8192);
  tcp::connection c;
  instant now{};

  explicit scripted(const tcp::config& cfg = test_config()) {
    c.reset({mem.data(), 8192}, {mem.data() + 8192, 8192}, cfg);
  }
  // What the connection sends now; payloads stand in as zeros of the right length.
  std::vector<tcp::segment> out() {
    std::vector<tcp::segment> v;
    while (auto o = c.next_output(now)) {
      o->seg.payload = std::span(zeros, o->payload_length);
      v.push_back(o->seg);
    }
    return v;
  }
  void in(std::uint8_t flags, std::uint32_t sequence, std::uint32_t ack, std::size_t payload = 0) {
    tcp::segment s;
    s.flags = flags;
    s.sequence = tcp::seq{sequence};
    s.acknowledgment = tcp::seq{ack};
    s.window = 8192;
    if (flags & tcp::flag::syn)
      s.mss = 1000;
    s.payload = std::span(zeros, payload);
    c.on_segment(s, now);
  }
  // Lets `d` pass, firing timers; everything sent meanwhile.
  std::vector<tcp::segment> wait(duration d) {
    const instant end = now + d;
    auto v = out();
    while (c.next_deadline() <= end) {
      now = c.next_deadline();
      c.on_timer(now);
      for (auto& s : out())
        v.push_back(s);
    }
    now = end;
    return v;
  }
  // Fires the next timer only (the retransmission timer, where nothing else is armed).
  std::vector<tcp::segment> next_timer() {
    now = c.next_deadline();
    c.on_timer(now);
    return out();
  }
  // Established by our active open: SND.NXT 1001, RCV.NXT 5001.
  void active() {
    c.open_active({1000}, now);
    (void)out();
    in(tcp::flag::syn | tcp::flag::ack, 5000, 1001);
    (void)out();
  }
  // SYN-RECEIVED from the peer's SYN; our SYN-ACK sent.
  void syn_received() {
    tcp::segment syn;
    syn.flags = tcp::flag::syn;
    syn.sequence = tcp::seq{5000};
    syn.window = 8192;
    syn.mss = 1000;
    c.open_passive(syn, {1000}, now);
    (void)out();
  }
  // 100 bytes sent at 1001, not acknowledged.
  void data_in_flight() {
    active();
    c.write(std::span(zeros, 100));
    (void)out();
  }
  // FIN-WAIT-1: our FIN at 1001, not acknowledged.
  void fin_wait_1() {
    active();
    c.shutdown_write();
    (void)out();
  }
  // LAST-ACK: the peer's FIN taken (RCV.NXT 5002), our FIN at 1001 sent.
  void last_ack() {
    active();
    in(tcp::flag::fin | tcp::flag::ack, 5001, 1001);
    (void)out();
    c.shutdown_write();
    (void)out();
  }
};

bool is(const tcp::segment& s, std::uint8_t flags) { return s.flags == flags; }
std::size_t count(const std::vector<tcp::segment>& v, std::uint8_t flags) {
  return static_cast<std::size_t>(
      std::count_if(v.begin(), v.end(), [&](const tcp::segment& s) { return is(s, flags); }));
}
constexpr std::uint8_t SYN = tcp::flag::syn, ACK = tcp::flag::ack, RST = tcp::flag::rst,
                       FIN = tcp::flag::fin;
} // namespace

// Active open.
TEST_CASE("tcp: peer: active open the peer accepts is acknowledged and established") {
  scripted p;
  p.c.open_active({1000}, p.now);
  auto syn = p.out();
  REQUIRE(syn.size() == 1u);
  CHECK(is(syn[0], SYN));
  p.in(SYN | ACK, 5000, 1001);
  auto ack = p.out();
  REQUIRE(ack.size() == 1u);
  CHECK(is(ack[0], ACK));
  CHECK(ack[0].acknowledgment == tcp::seq{5001});
  CHECK(p.c.current() == tcp::state::established);
}
TEST_CASE("tcp: peer: active open the peer refuses fails with connection refused") {
  scripted p;
  p.c.open_active({1000}, p.now);
  (void)p.out();
  p.in(RST | ACK, 0, 1001);
  CHECK(p.c.finished());
  CHECK(p.c.error() == io::error::connection_refused);
  CHECK(p.out().empty()); // no answer to a RST
}
TEST_CASE("tcp: peer: a SYN-ACK after our SYN retransmission still establishes") {
  scripted p;
  p.c.open_active({1000}, p.now);
  (void)p.out();
  auto resent = p.wait(milliseconds(1500)); // the 1 s RTO fired once
  REQUIRE(count(resent, SYN) == 1u);
  p.in(SYN | ACK, 5000, 1001);
  CHECK(p.c.current() == tcp::state::established);
  CHECK(p.wait(seconds(10)).size() == 1u); // the ACK of the SYN-ACK, no more SYNs
}
TEST_CASE("tcp: peer: a duplicate SYN-ACK when established is acknowledged again, no more") {
  scripted p;
  p.active();
  p.in(SYN | ACK, 5000, 1001);
  auto v = p.out();
  REQUIRE(v.size() == 1u);
  CHECK(is(v[0], ACK));
  CHECK(v[0].acknowledgment == tcp::seq{5001});
  CHECK(p.c.current() == tcp::state::established);
  CHECK(!p.c.error().has_value());
}

// Passive open.
TEST_CASE("tcp: peer: passive open the peer accepts is established") {
  scripted p;
  p.syn_received();
  p.in(ACK, 5001, 1001);
  CHECK(p.c.current() == tcp::state::established);
  CHECK(p.out().empty());
}
TEST_CASE("tcp: peer: passive open the peer resets is refused, not reset") {
  scripted p;
  p.syn_received();
  p.in(RST, 5001, 0);
  CHECK(p.c.finished());
  CHECK(p.c.error() == io::error::connection_refused);
  CHECK(p.out().empty());
}
TEST_CASE("tcp: peer: the ACK after our SYN-ACK retransmission still establishes") {
  scripted p;
  p.syn_received();
  auto resent = p.wait(milliseconds(1500));
  REQUIRE(count(resent, SYN | ACK) == 1u);
  p.in(ACK, 5001, 1001);
  CHECK(p.c.current() == tcp::state::established);
  CHECK(p.wait(seconds(10)).empty());
}
TEST_CASE("tcp: peer: a retransmitted SYN in SYN-RECEIVED gets the SYN-ACK again") {
  scripted p;
  p.syn_received();
  p.in(SYN, 5000, 0);
  auto v = p.out();
  REQUIRE(v.size() == 1u);
  CHECK(is(v[0], SYN | ACK));
  CHECK(v[0].sequence == tcp::seq{1000});
  CHECK(p.c.current() == tcp::state::syn_received);
}
TEST_CASE("tcp: peer: an unanswered SYN-ACK is retried, then the connection times out") {
  scripted p;
  p.syn_received();
  auto v = p.wait(seconds(600));
  CHECK(p.c.finished());
  CHECK(p.c.error() == io::error::timed_out);
  CHECK_EQ(count(v, SYN | ACK), 7u); // max_syn_retransmissions
}

// Data.
TEST_CASE("tcp: peer: acknowledged data leaves the send buffer and is not resent") {
  scripted p;
  p.data_in_flight();
  p.in(ACK, 5001, 1101);
  CHECK_EQ(p.c.unsent_or_unacked(), 0u);
  CHECK(p.wait(seconds(10)).empty());
}
TEST_CASE("tcp: peer: a reset in answer to data fails the connection with reset") {
  scripted p;
  p.data_in_flight();
  p.in(RST, 5001, 0);
  CHECK(p.c.finished());
  CHECK(p.c.error() == io::error::connection_reset);
  CHECK(p.wait(seconds(10)).empty());
}
TEST_CASE("tcp: peer: an ACK after the retransmission ends retransmitting") {
  scripted p;
  p.data_in_flight();
  auto resent = p.next_timer();
  CHECK_EQ(p.c.stats().retransmissions, 1u);
  REQUIRE(!resent.empty());
  p.in(ACK, 5001, 1101);
  CHECK_EQ(p.c.unsent_or_unacked(), 0u);
  CHECK(p.wait(seconds(30)).empty());
  CHECK_EQ(p.c.stats().retransmissions, 1u);
}
TEST_CASE("tcp: an ACK sent while retransmitting carries the highest sequence number sent") {
  // After a timeout the connection resends from SND.UNA. Its ACKs must still be numbered
  // at the highest byte sent: one numbered below the peer's RCV.NXT is unacceptable there
  // and its acknowledgment discarded (two such peers dropped each other's ACKs until both
  // timed out). The peer here received all 3000 bytes; their ACK was lost.
  scripted p;
  p.active();
  p.c.write(std::span(zeros, 3000));
  REQUIRE(p.out().size() == 3u); // 1001..4001
  auto resent = p.next_timer();
  REQUIRE(!resent.empty());
  CHECK(resent[0].sequence == tcp::seq{1001});
  p.in(ACK, 5101, 1001, 100); // out of order: acknowledged at once
  auto v = p.out();
  REQUIRE(!v.empty());
  const auto& ack = v.back();
  CHECK(ack.acknowledgment == tcp::seq{5001});
  CHECK(ack.sequence == tcp::seq{4001});
}

TEST_CASE("tcp: an abort while retransmitting resets at the highest sequence number sent") {
  scripted p;
  p.active();
  p.c.write(std::span(zeros, 3000));
  (void)p.out();
  (void)p.next_timer();
  p.c.abort();
  auto v = p.out();
  REQUIRE(v.size() == 1u);
  CHECK(is(v[0], RST | ACK));
  CHECK(v[0].sequence == tcp::seq{4001}); // the peer's RCV.NXT: an exact reset (RFC 5961)
}

TEST_CASE("tcp: peer: a repeated ACK changes nothing and sends nothing") {
  scripted p;
  p.data_in_flight();
  p.in(ACK, 5001, 1101);
  p.in(ACK, 5001, 1101);
  CHECK(p.out().empty());
  CHECK(p.c.current() == tcp::state::established);
  CHECK_EQ(p.c.stats().retransmissions, 0u);
}

// Our FIN, first (FIN-WAIT-1).
TEST_CASE("tcp: peer: our FIN acknowledged moves to FIN-WAIT-2, the peer's FIN to TIME-WAIT") {
  scripted p;
  p.fin_wait_1();
  p.in(ACK, 5001, 1002);
  CHECK(p.c.current() == tcp::state::fin_wait_2);
  p.in(FIN | ACK, 5001, 1002);
  CHECK(p.c.current() == tcp::state::time_wait);
  auto v = p.out();
  REQUIRE(v.size() == 1u);
  CHECK(v[0].acknowledgment == tcp::seq{5002});
}
TEST_CASE("tcp: peer: a reset in FIN-WAIT-1 closes the connection") {
  scripted p;
  p.fin_wait_1();
  p.in(RST, 5001, 0);
  CHECK(p.c.finished());
  CHECK(p.wait(seconds(10)).empty());
}
TEST_CASE("tcp: peer: our FIN acknowledged after its retransmission moves to FIN-WAIT-2") {
  scripted p;
  p.fin_wait_1();
  auto resent = p.next_timer();
  REQUIRE(count(resent, FIN | ACK) == 1u);
  p.in(ACK, 5001, 1002);
  CHECK(p.c.current() == tcp::state::fin_wait_2);
}
TEST_CASE("tcp: peer: an unanswered FIN is retried, then the connection times out") {
  scripted p;
  p.fin_wait_1();
  auto v = p.wait(seconds(1800));
  CHECK(p.c.finished());
  CHECK(p.c.error() == io::error::timed_out);
  CHECK_EQ(count(v, FIN | ACK), 12u); // max_retransmissions
}
TEST_CASE("tcp: peer: a FIN repeated in TIME-WAIT is acknowledged and restarts 2 MSL") {
  scripted p;
  p.fin_wait_1();
  p.in(FIN | ACK, 5001, 1002); // FIN-WAIT-1 straight to TIME-WAIT
  (void)p.out();
  REQUIRE(p.c.current() == tcp::state::time_wait);
  (void)p.wait(seconds(50));
  p.in(FIN | ACK, 5001, 1002); // our ACK was lost: the peer sends its FIN again
  auto v = p.out();
  REQUIRE(v.size() == 1u);
  CHECK(is(v[0], ACK));
  CHECK(v[0].acknowledgment == tcp::seq{5002});
  (void)p.wait(seconds(50)); // 100 s after entering, 50 after the repeat
  CHECK(p.c.current() == tcp::state::time_wait);
  (void)p.wait(seconds(11));
  CHECK(p.c.finished());
  CHECK(!p.c.error().has_value());
}

// Our FIN, second (LAST-ACK).
TEST_CASE("tcp: peer: our FIN acknowledged in LAST-ACK closes cleanly") {
  scripted p;
  p.last_ack();
  REQUIRE(p.c.current() == tcp::state::last_ack);
  p.in(ACK, 5002, 1002);
  CHECK(p.c.finished());
  CHECK(!p.c.error().has_value());
}
TEST_CASE("tcp: peer: a reset in LAST-ACK closes the connection") {
  scripted p;
  p.last_ack();
  p.in(RST, 5002, 0);
  CHECK(p.c.finished());
  CHECK(p.wait(seconds(10)).empty());
}
TEST_CASE("tcp: peer: the ACK after our FIN's retransmission in LAST-ACK closes cleanly") {
  scripted p;
  p.last_ack();
  auto resent = p.next_timer();
  REQUIRE(count(resent, FIN | ACK) == 1u);
  p.in(ACK, 5002, 1002);
  CHECK(p.c.finished());
  CHECK(!p.c.error().has_value());
}
TEST_CASE("tcp: peer: a FIN repeated in CLOSE-WAIT is acknowledged again") {
  scripted p;
  p.active();
  p.in(FIN | ACK, 5001, 1001);
  (void)p.out();
  REQUIRE(p.c.current() == tcp::state::close_wait);
  p.in(FIN | ACK, 5001, 1001);
  auto v = p.out();
  REQUIRE(v.size() == 1u);
  CHECK(v[0].acknowledgment == tcp::seq{5002});
  CHECK(p.c.current() == tcp::state::close_wait);
}
TEST_CASE("tcp: peer: an unanswered FIN in LAST-ACK is retried, then the connection times out") {
  scripted p;
  p.last_ack();
  auto v = p.wait(seconds(1800));
  CHECK(p.c.finished());
  CHECK(p.c.error() == io::error::timed_out);
  CHECK_EQ(count(v, FIN | ACK), 12u);
}

// Keep-alive.
namespace {
tcp::config keepalive_config() {
  auto ka = test_config();
  ka.keepalive = true;
  ka.keepalive_idle = seconds(10);
  ka.keepalive_interval = seconds(1);
  ka.keepalive_probes = 3;
  return ka;
}
} // namespace
TEST_CASE("tcp: peer: an answered keep-alive probe keeps the connection, idle timer restarted") {
  scripted p(keepalive_config());
  p.active();
  auto v = p.wait(seconds(10));
  REQUIRE(v.size() == 1u); // the probe
  p.in(ACK, 5001, 1001);
  CHECK(p.wait(seconds(9)).empty()); // a full idle period again before the next
  CHECK(p.c.current() == tcp::state::established);
}
TEST_CASE("tcp: peer: a reset in answer to a keep-alive probe fails the connection") {
  scripted p(keepalive_config());
  p.active();
  (void)p.wait(seconds(10));
  p.in(RST, 5001, 0);
  CHECK(p.c.finished());
  CHECK(p.c.error() == io::error::connection_reset);
}
TEST_CASE("tcp: peer: an answer to the second keep-alive probe keeps the connection") {
  scripted p(keepalive_config());
  p.active();
  auto v = p.wait(seconds(11) + milliseconds(500)); // the probe and one repeat
  REQUIRE(v.size() == 2u);
  p.in(ACK, 5001, 1001);
  (void)p.wait(seconds(5));
  CHECK(p.c.current() == tcp::state::established);
  CHECK(!p.c.error().has_value());
}
TEST_CASE("tcp: peer: two answers to one keep-alive probe change nothing") {
  scripted p(keepalive_config());
  p.active();
  (void)p.wait(seconds(10));
  p.in(ACK, 5001, 1001);
  p.in(ACK, 5001, 1001);
  CHECK(p.out().empty());
  CHECK(p.c.current() == tcp::state::established);
}

// --- The accepted deviations of decision 0022, each as the record describes it ----------

TEST_CASE("tcp: deviation: the initial window is 10 segments, and initial_window sets it") {
  for (const std::uint32_t iw : {10u, 4u}) {
    tcp::config cfg = test_config(); // MSS 1000
    cfg.initial_window = iw;
    harness h(cfg, cfg, 32768, 32768, 32768);
    h.connect();
    CHECK_EQ(h.c[0].cwnd(), iw * 1000u);
    h.w.q.clear();
    const auto before = h.data_segments[0];
    const auto data = pattern(20000, 5);
    h.c[0].write(data);
    h.flush(0); // the first flight, before any ACK
    CHECK_EQ(h.data_segments[0] - before, std::uint64_t{iw});
  }
}

TEST_CASE("tcp: deviation: the RTO floor is 200 ms, and rto_min sets it") {
  for (const auto floor : {milliseconds(200), milliseconds(50)}) {
    tcp::config cfg = test_config();
    cfg.rto_min = floor;
    scripted p(cfg);
    p.active(); // an RTT sample of zero from the handshake
    p.c.write(std::span(zeros, 100));
    const instant sent = p.now;
    REQUIRE(p.out().size() == 1u);
    CHECK((p.c.next_deadline() - sent) == floor);
  }
}

TEST_CASE("tcp: deviation: TIME-WAIT lasts 2 MSL, 60 s (MSL 30 s)") {
  scripted p;
  p.active();
  p.c.shutdown_write();
  (void)p.out();
  p.in(FIN | ACK, 5001, 1002); // acknowledges our FIN and closes theirs
  (void)p.out();
  REQUIRE(p.c.current() == tcp::state::time_wait);
  (void)p.wait(seconds(60) - nanoseconds(1));
  CHECK(p.c.current() == tcp::state::time_wait);
  (void)p.wait(nanoseconds(1));
  CHECK(p.c.current() == tcp::state::closed);
}

TEST_CASE("tcp: deviation: ICMP unreachable is a soft error once synchronized") {
  // In SYN-SENT a hard error aborts (tested at the stack level, RFC 5927); established,
  // the same error is only remembered and reported if the connection times out.
  scripted p;
  p.data_in_flight();
  CHECK(p.c.on_icmp_error(io::error::connection_refused, true, tcp::seq{1001}));
  CHECK(p.c.current() == tcp::state::established);
  CHECK(!p.c.error().has_value());
  // The retransmissions go unanswered until the connection gives up.
  for (int i = 0; i < 64 && p.c.current() != tcp::state::closed; ++i)
    (void)p.next_timer();
  REQUIRE(p.c.current() == tcp::state::closed);
  CHECK(p.c.error() == io::error::connection_refused); // not timed_out
}

// --- phase 7 review: pushes, FINs and probes at a closed window --------------------------

namespace {
// A passive connection that sent `n` bytes, all acknowledged by a peer that then closed
// its window: what remains is held for the persist timer.
struct zero_window_sender {
  tcp::config cfg{};
  std::vector<std::byte> rx = std::vector<std::byte>(8192), tx = std::vector<std::byte>(8192);
  tcp::connection c;
  instant now{};
  std::uint32_t acked = 0;
  explicit zero_window_sender(std::size_t n) {
    cfg.mss = 1000;
    c.reset(rx, tx, cfg);
    tcp::segment syn;
    syn.flags = tcp::flag::syn;
    syn.sequence = {100};
    syn.window = 65535;
    syn.mss = 1000;
    c.open_passive(syn, {5000}, now);
    (void)c.next_output(now);
    peer_ack(3000);
    std::vector<std::byte> data(n, std::byte{'x'});
    c.write(data);
    while (auto o = c.next_output(now))
      acked += static_cast<std::uint32_t>(o->payload_length);
    now = now + milliseconds(10);
    peer_ack(0); // everything acknowledged, window closed
    while (c.next_output(now)) {
    }
  }
  void peer_ack(std::uint16_t window) {
    tcp::segment a;
    a.flags = tcp::flag::ack;
    a.sequence = {101};
    a.acknowledgment = {5001 + acked};
    a.window = window;
    c.on_segment(a, now);
  }
  // Runs timers until `end`; `answer` makes the peer ACK each probe (window still 0).
  bool rst_sent = false;
  void run_until(instant end, bool answer) {
    while (now < end && c.current() != tcp::state::closed) {
      const instant t = c.next_deadline();
      if (t == instant::max() || t > end)
        break;
      now = t;
      c.on_timer(now);
      bool probed = false;
      while (auto o = c.next_output(now)) {
        rst_sent |= (o->seg.flags & tcp::flag::rst) != 0;
        probed |= o->payload_length > 0 || (o->seg.flags & tcp::flag::fin) != 0;
      }
      if (answer && probed && c.current() != tcp::state::closed)
        peer_ack(0);
    }
  }
};
} // namespace

// Phase 7 review: a push is spent when everything written before it has been sent, by
// whatever path gets SND.NXT there; it used to be cleared only on the ordinary send path,
// so a later small write went out unheld by Nagle.
TEST_CASE("tcp: a push spent by a zero-window probe does not push later writes") {
  zero_window_sender z(1000);
  const std::vector<std::byte> one(1, std::byte{'p'});
  REQUIRE(z.c.write(one) == 1u);
  z.c.push();
  REQUIRE(!z.c.next_output(z.now).has_value()); // the window is closed: held
  const instant t = z.c.next_deadline();
  REQUIRE(t != instant::max());
  z.now = t;
  z.c.on_timer(t);
  const auto probe = z.c.next_output(z.now);
  REQUIRE(probe.has_value());
  REQUIRE(probe->payload_length == 1u); // the pushed byte, as the probe
  z.acked += 1;
  z.peer_ack(8000);
  // 1500 bytes: a full segment goes; the 500-byte tail is held behind it (Nagle), unless
  // the stale push sends it.
  const std::vector<std::byte> more(1500, std::byte{'s'});
  REQUIRE(z.c.write(more) == 1500u);
  const auto first = z.c.next_output(z.now);
  REQUIRE(first.has_value());
  CHECK_EQ(first->payload_length, 1000u);
  CHECK(!z.c.next_output(z.now).has_value()); // the push was spent
}

// Phase 7 review: a FIN with no data to ride on went out at once whatever the peer's
// window, outside a closed one, and its RTO counted the peer's refusals as losses.
TEST_CASE("tcp: a FIN with no room in a closed window waits for the persist timer") {
  zero_window_sender z(1000); // everything acknowledged, window closed
  z.c.shutdown_write();
  CHECK(!z.c.next_output(z.now).has_value()); // not sent outside the window
  const instant t = z.c.next_deadline();
  REQUIRE(t != instant::max());
  CHECK(t - z.now >= milliseconds(200)); // the persist timer, not at once
  z.now = t;
  z.c.on_timer(t);
  const auto fin = z.c.next_output(z.now);
  REQUIRE(fin.has_value());
  CHECK((fin->seg.flags & tcp::flag::fin) != 0);
  CHECK_EQ(fin->payload_length, 0u);
  CHECK_EQ(z.c.stats().window_probes, 1u); // sent as the probe
  CHECK_EQ(z.c.stats().retransmissions, 0u);
  z.acked += 1; // the peer accepts the FIN at its closed window (as Linux and vtr do)
  z.peer_ack(0);
  CHECK(z.c.current() == tcp::state::fin_wait_2);
}

TEST_CASE("tcp: a FIN probe the peer never answers ends in a reset (R2), not a loop") {
  zero_window_sender z(1000);
  z.c.shutdown_write();
  while (z.c.next_output(z.now)) {
  }
  z.run_until(z.now + seconds(24 * 3600), false);
  REQUIRE(z.c.current() == tcp::state::closed);
  CHECK(z.c.error() == io::error::timed_out);
  CHECK(z.rst_sent);
  CHECK(z.c.stats().window_probes >= 2u);  // the FIN went again at each expiry
  CHECK(z.c.stats().window_probes <= 13u); // max_retransmissions probes, then reset
}

TEST_CASE("tcp: a FIN probe answered with the window still closed is resent at the next expiry") {
  zero_window_sender z(1000);
  z.c.shutdown_write();
  REQUIRE(!z.c.next_output(z.now).has_value()); // arms the persist timer
  for (int i = 1; i <= 3; ++i) {
    const instant t = z.c.next_deadline();
    REQUIRE(t != instant::max());
    z.now = t;
    z.c.on_timer(t);
    const auto fin = z.c.next_output(z.now);
    REQUIRE(fin.has_value());
    CHECK((fin->seg.flags & tcp::flag::fin) != 0);
    z.peer_ack(0); // the peer refuses it: acknowledges nothing new, window 0
  }
  CHECK_EQ(z.c.stats().window_probes, 3u);
  CHECK(z.c.current() == tcp::state::fin_wait_1); // answered probes never time it out
  z.peer_ack(4000); // the window opens: the FIN goes at once, under the RTO
  const auto fin = z.c.next_output(z.now);
  REQUIRE(fin.has_value());
  CHECK((fin->seg.flags & tcp::flag::fin) != 0);
}

// M3 review M3N-1: a FIN probe lost on the way, then a window update opening the window,
// left the FIN outstanding with no RTO and no persist timer: FIN-WAIT-1 for good.
TEST_CASE("tcp: a lost FIN probe is resent when the window opens") {
  zero_window_sender z(1000);
  z.c.shutdown_write();
  REQUIRE(!z.c.next_output(z.now).has_value());
  const instant t = z.c.next_deadline();
  REQUIRE(t != instant::max());
  z.now = t;
  z.c.on_timer(t);
  const auto lost = z.c.next_output(z.now); // the FIN probe, dropped on the wire
  REQUIRE(lost.has_value());
  REQUIRE((lost->seg.flags & tcp::flag::fin) != 0);
  z.peer_ack(4000); // a window update: ACK = SND.UNA, the window open
  auto fin = z.c.next_output(z.now);
  if (!fin) { // at the latest when a timer expires
    const instant d = z.c.next_deadline();
    REQUIRE(d != instant::max());
    z.now = d;
    z.c.on_timer(d);
    fin = z.c.next_output(z.now);
  }
  REQUIRE(fin.has_value());
  CHECK((fin->seg.flags & tcp::flag::fin) != 0);
  z.acked += 1;
  z.peer_ack(4000);
  CHECK(z.c.current() == tcp::state::fin_wait_2);
}

// M3 review M3N-13: a FIN probe the host could not send (no transmit buffer) goes again.
TEST_CASE("tcp: a FIN probe the host could not send goes again") {
  zero_window_sender z(1000);
  z.c.shutdown_write();
  REQUIRE(!z.c.next_output(z.now).has_value());
  const instant t = z.c.next_deadline();
  REQUIRE(t != instant::max());
  z.now = t;
  z.c.on_timer(t);
  const auto refused = z.c.next_output(z.now);
  REQUIRE(refused.has_value());
  REQUIRE((refused->seg.flags & tcp::flag::fin) != 0);
  z.c.not_sent(*refused);
  const auto again = z.c.next_output(z.now); // at once, not at the next persist expiry
  REQUIRE(again.has_value());
  CHECK((again->seg.flags & tcp::flag::fin) != 0);
}

namespace {
// A passive connection with a 2000-byte receive ring that the peer has filled: our
// window is zero. Returns the peer's next sequence number.
struct full_receiver {
  tcp::config cfg{};
  std::vector<std::byte> rx = std::vector<std::byte>(2000), tx = std::vector<std::byte>(8192);
  std::vector<std::byte> data = std::vector<std::byte>(1000, std::byte{1});
  tcp::connection c;
  instant now{};
  full_receiver() {
    cfg.mss = 1000;
    c.reset(rx, tx, cfg);
    tcp::segment syn;
    syn.flags = tcp::flag::syn;
    syn.sequence = {100};
    syn.window = 65535;
    syn.mss = 1000;
    c.open_passive(syn, {5000}, now);
    (void)c.next_output(now);
    c.on_segment(peer(101), now);
    for (std::uint32_t i = 0; i < 2; ++i) {
      tcp::segment d = peer(101 + 1000 * i);
      d.payload = data;
      c.on_segment(d, now);
      while (c.next_output(now)) {
      }
    }
    now = now + seconds(1);
  }
  static tcp::segment peer(std::uint32_t seq) {
    tcp::segment a;
    a.flags = tcp::flag::ack;
    a.sequence = {seq};
    a.acknowledgment = {5001};
    a.window = 65535;
    return a;
  }
};
} // namespace

TEST_CASE("tcp: a window probe at a zero receive window is answered with the window") {
  // RFC 9293 3.10.7.4, RFC 1122 4.2.2.17. Before, it was dropped without an ACK.
  full_receiver f;
  REQUIRE(f.c.readable_bytes() == 2000u); // the ring is full: the window is zero
  tcp::segment p = full_receiver::peer(2101);
  p.payload = std::span(f.data).first(1);
  f.c.on_segment(p, f.now);
  auto o = f.c.next_output(f.now);
  REQUIRE(o.has_value());
  CHECK_EQ(o->seg.acknowledgment.v, 2101u); // the probe byte is not taken
  CHECK_EQ(o->seg.window, 0u);
  CHECK_EQ(f.c.readable_bytes(), 2000u);
}

TEST_CASE("tcp: a FIN at a zero receive window is accepted and acknowledged") {
  full_receiver f;
  tcp::segment fin = full_receiver::peer(2101);
  fin.flags = tcp::flag::fin | tcp::flag::ack;
  f.c.on_segment(fin, f.now);
  CHECK(f.c.current() == tcp::state::close_wait);
  bool acked = false;
  while (auto o = f.c.next_output(f.now))
    acked |= o->seg.acknowledgment.v == 2102u;
  CHECK(acked);
  CHECK_EQ(f.c.readable_bytes(), 2000u); // the data before it is still there to read
}

TEST_CASE("tcp: a peer that stops answering zero-window probes is reset (R2), even orphaned") {
  // Before: probes were never counted, so a closed (orphaned) connection stayed in
  // FIN-WAIT-1 probing every 60 s forever, holding its slot.
  zero_window_sender z(6000);
  z.now = z.now + seconds(30);
  z.c.shutdown_write();
  z.c.orphan(z.now);
  while (z.c.next_output(z.now)) {
  }
  z.run_until(z.now + seconds(24 * 3600), false);
  REQUIRE(z.c.current() == tcp::state::closed);
  CHECK(z.c.error() == io::error::timed_out);
  CHECK(z.rst_sent);
  CHECK(z.c.stats().window_probes <= 13u); // max_retransmissions (12) probes, then reset
}

TEST_CASE("tcp: a zero window the peer keeps answering stays open (RFC 1122 4.2.2.17)") {
  zero_window_sender z(6000);
  z.run_until(z.now + seconds(24 * 3600), true);
  CHECK(z.c.current() == tcp::state::established);
  CHECK(z.c.stats().window_probes > 100u); // a day of probes, one a minute
  // The window opens: the held data goes.
  z.peer_ack(3000);
  bool sent = false;
  while (auto o = z.c.next_output(z.now))
    sent |= o->payload_length > 0;
  CHECK(sent);
}
