// The TCP state machine in isolation: two connections joined by a simulated wire with
// virtual time, loss and reordering (the full stack is tested in netstack).
#include <vtr/core/panic.hpp>
#include <vtr/tcp/tcp.hpp>
#include <vtr/testing/testing.hpp>

#include <cstdio>
#include <cstring>
#include <deque>
#include <random>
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
  std::deque<packet> q;
  std::uint64_t delivered = 0, dropped = 0;
};

struct harness {
  std::vector<std::byte> mem = std::vector<std::byte>(4 * 8192);
  tcp::connection c[2];
  wire w;
  instant now{};
  tcp::config cfg{};

  explicit harness(std::size_t rx0 = 8192, std::size_t rx1 = 8192) {
    cfg.mss = 1000;
    c[0].reset({mem.data(), rx0}, {mem.data() + 8192, 8192}, cfg);
    c[1].reset({mem.data() + 16384, rx1}, {mem.data() + 24576, 8192}, cfg);
  }
  void flush(int from) {
    while (auto o = c[from].next_output(now)) {
      std::vector<std::byte> buf(tcp::header_length(o->with_mss) + o->payload_length);
      o->seg.source_port = from == 0 ? 1000 : 80;
      o->seg.destination_port = from == 0 ? 80 : 1000;
      c[from].copy_payload(*o, std::span(buf).subspan(tcp::header_length(o->with_mss)));
      tcp::write(buf, o->seg, from == 0 ? A : B, from == 0 ? B : A);
      if (from == 0 && o->payload_length > 0 && ++w.sent_data == w.drop_nth) {
        ++w.dropped;
        continue;
      }
      if (std::uniform_real_distribution<>(0, 1)(w.rng) < w.loss) {
        ++w.dropped;
        continue;
      }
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
  for (std::uint64_t seed = 1; seed <= 6; ++seed) {
    harness h;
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

TEST_CASE("tcp: abort resets the peer; silence times out") {
  {
    harness h;
    h.connect();
    h.c[0].abort();
    REQUIRE(h.run_until([&] { return h.c[1].finished(); }));
    CHECK(h.c[1].error() == io::error::connection_reset);
    CHECK(h.c[0].error() == io::error::connection_aborted);
  }
  {
    harness h;
    h.connect();
    h.w.loss = 1.0;
    auto d = pattern(100, 7);
    h.c[0].write(d);
    REQUIRE(h.run_until([&] { return h.c[0].finished(); }));
    CHECK(h.c[0].error() == io::error::timed_out);
    CHECK_EQ(h.c[0].stats().timeouts, 12u);
  }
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
  seg[5] ^= std::byte{1};
  CHECK(!tcp::parse(seg, A, B, true).has_value());
  seg[12] = std::byte{0x10}; // data offset 4 bytes: invalid
  CHECK(!tcp::parse(seg, A, B, false).has_value());
  CHECK(!tcp::parse(std::span(seg, 10), A, B, false).has_value());
}
