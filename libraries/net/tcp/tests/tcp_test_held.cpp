// tcp_test: what a writer promised to follow with more (write()'s `more`, held()): what stays
// and what goes, who lets it go, and that no timer takes a connection that holds something for
// one that is stuck. The scaffolding and the list of files are in tcp_test.hpp. A full segment
// is 1000 bytes here.
#include "tcp_test.hpp"

#include <random>

namespace {
// Without Nagle's algorithm, which would hold bytes of its own.
tcp::config plain_config() {
  tcp::config cfg = test_config();
  cfg.nodelay = true;
  return cfg;
}
// A connection whose peer has `room` for what side 0 sends.
struct joined : harness {
  explicit joined(std::size_t room = 32768, const tcp::config& writer = plain_config(),
                  std::size_t buffer = 8192)
      : harness(writer, plain_config(), 8192, room, buffer) {
    connect();
  }
};
// Writes `bytes` and lets the connection send. Returns how many data segments went.
std::uint64_t sends(harness& h, std::size_t bytes, bool more) {
  const std::uint64_t before = h.data_segments[0];
  const auto data = pattern(bytes, 3);
  VTR_ASSERT(h.c[0].write(data, more) == bytes);
  h.flush(0);
  return h.data_segments[0] - before;
}
std::size_t last_length(const harness& h) { return h.sent[0].back().payload_length; }

// Side 1 has 2000 bytes of room, never reads, and side 0 has filled them.
struct closed_window : joined {
  closed_window() : joined(2000) {
    VTR_ASSERT(sends(*this, 2000, false) == 2);
    VTR_ASSERT(run_until([&] { return c[0].send_window() == 0 && c[0].unsent_or_unacked() == 0; }));
  }
  // Ten minutes of side 0's timers, each at its time.
  void ten_minutes() {
    const instant end = now + seconds(600);
    (void)run_until([&] {
      return std::min(c[0].next_deadline(), c[1].next_deadline()) > end && w.on_way.empty();
    });
    now = end;
  }
};
} // namespace

TEST_CASE("tcp: bytes written with more wait, and a write without it takes them along") {
  joined h;
  CHECK_EQ(sends(h, 100, true), 0u);
  CHECK(h.c[0].held());
  CHECK(!h.c[0].data_due());
  CHECK(h.c[0].next_deadline() == instant::max());
  CHECK_EQ(sends(h, 100, true), 0u);
  CHECK_EQ(sends(h, 100, false), 1u);
  CHECK_EQ(last_length(h), 300u);
  CHECK(!h.c[0].held());
  // Each write says it anew.
  CHECK_EQ(sends(h, 100, false), 1u);
}

TEST_CASE("tcp: full segments never wait, and what is left after the last one does") {
  for (const std::uint32_t burst : {0u, 8000u}) {
    joined h;
    h.burst[0] = burst;
    CHECK_EQ(sends(h, 2500, true), 2u);
    CHECK_EQ(last_length(h), 1000u);
    CHECK(h.c[0].held());
    CHECK_EQ(sends(h, 499, true), 0u);
    CHECK_EQ(sends(h, 1, true), 1u); // the segment is full
    CHECK_EQ(last_length(h), 1000u);
    CHECK(!h.c[0].held());
    CHECK_EQ(sends(h, 3000, true), 3u); // and a whole number of them leaves nothing
    CHECK_EQ(h.c[0].sent_mark(), h.c[0].written_mark());
    // What came without a promise before one goes with it.
    CHECK_EQ(h.c[0].write(pattern(100, 1)), 100u);
    CHECK_EQ(sends(h, 100, true), 1u);
    CHECK_EQ(last_length(h), 200u);
  }
}

TEST_CASE("tcp: release, push and shutdown_write let go of what is held") {
  for (int how = 0; how < 3; ++how) {
    joined h;
    REQUIRE(sends(h, 100, true) == 0u);
    if (how == 0)
      h.c[0].release();
    else if (how == 1)
      h.c[0].push();
    else
      h.c[0].shutdown_write();
    CHECK_EQ(h.c[0].data_due(), true);
    h.flush(0);
    CHECK_EQ(h.data_segments[0], 1u);
    CHECK_EQ(last_length(h), 100u);
    CHECK_EQ(h.data_fin_segments[0], how == 2 ? 1u : 0u); // the FIN rides on it
  }
}

TEST_CASE("tcp: an acknowledgment is not kept for what is held") {
  joined h;
  REQUIRE(sends(h, 100, true) == 0u);
  CHECK_EQ(h.c[1].write(pattern(2000, 2)), 2000u);
  REQUIRE(h.run_until([&] { return h.c[1].unsent_or_unacked() == 0; }));
  CHECK(h.c[0].held());
  CHECK_EQ(h.data_segments[0], 0u);
}

TEST_CASE(
    "tcp: behind a closed window, what is held is not asked for, and the peer is no less alive") {
  closed_window h;
  REQUIRE(sends(h, 100, true) == 0u);
  CHECK(h.c[0].next_deadline() == instant::max());
  h.ten_minutes();
  CHECK_EQ(h.c[0].stats().window_probes, 0u);
  CHECK(!h.c[0].error().has_value());
  h.c[0].release(); // the same bytes, given: now the window is asked for
  h.flush(0);
  h.ten_minutes();
  CHECK(h.c[0].stats().window_probes > 5u);
  CHECK(!h.c[0].error().has_value());
}

TEST_CASE("tcp: behind a closed window, full segments are asked for, promised or not") {
  closed_window h;
  REQUIRE(sends(h, 1100, true) == 0u);
  // The peer has room again, and its word of that is lost.
  std::byte room[4000];
  h.w.loss = 1.0;
  CHECK_EQ(h.c[1].read(room), 2000u);
  h.flush(1);
  h.w.loss = 0;
  REQUIRE(h.run_until([&] { return h.c[0].stats().window_probes > 0; }));
  CHECK(h.run_until([&] { return h.c[1].readable_bytes() >= 1000u; }));
}

TEST_CASE("tcp: a window that takes a part of what is held doesn't get it, and no timer runs") {
  joined h(8192);
  REQUIRE(sends(h, 100, false) == 1u);
  REQUIRE(h.run_until([&] { return h.c[0].unsent_or_unacked() == 0 && h.w.on_way.empty(); }));
  const tcp::seq all{h.c[0].sent_mark()};
  peer_ack(h, all, 500);
  CHECK_EQ(sends(h, 900, true), 0u);
  CHECK(h.c[0].held());
  CHECK(h.c[0].next_deadline() == instant::max());
  // More than a segment is there: what fits goes when the timer for small windows runs out.
  CHECK_EQ(sends(h, 2100, true), 0u);
  CHECK(!h.c[0].held());
  const instant sws = h.c[0].next_deadline();
  REQUIRE(sws != instant::max());
  h.now = sws;
  h.c[0].on_timer(sws);
  h.flush(0);
  CHECK_EQ(h.data_segments[0], 2u);
  CHECK_EQ(last_length(h), 500u);
}

TEST_CASE("tcp: a window probe's timer stops when what it ran for is held again") {
  closed_window h;
  REQUIRE(sends(h, 1100, true) == 0u);
  CHECK(h.c[0].persist_deadline() != instant::max());
  // The peer takes the full segment, which fills its room again.
  std::byte room[1000];
  CHECK_EQ(h.c[1].read(room), 1000u);
  h.flush(1);
  REQUIRE(h.run_until([&] {
    return h.c[1].readable_bytes() == 2000u && h.c[0].unsent_or_unacked() == 100u &&
           h.c[0].send_window() == 0u;
  }));
  CHECK(h.c[0].held());
  h.ten_minutes();
  CHECK_EQ(h.c[0].stats().window_probes, 0u);
  CHECK(h.c[0].next_deadline() == instant::max());
  CHECK(!h.c[0].error().has_value());
}

TEST_CASE("tcp: keep-alive asks while something is held, and finds a peer that is gone") {
  auto ka = plain_config();
  ka.keepalive = true;
  ka.keepalive_idle = seconds(10);
  ka.keepalive_interval = seconds(1);
  ka.keepalive_probes = 3;
  joined h(8192, ka);
  REQUIRE(sends(h, 100, true) == 0u);
  const instant start = h.now;
  REQUIRE(h.run_until([&] { return h.now >= start + seconds(25); }));
  CHECK(h.c[0].stats().keepalive_probes >= 2u);
  CHECK(!h.c[0].error().has_value());
  h.w.loss = 1.0;
  REQUIRE(h.run_until([&] { return h.c[0].finished(); }));
  CHECK(h.c[0].error() == io::error::timed_out);
}

TEST_CASE("tcp: a send ring of fewer than four full segments holds nothing") {
  joined least(32768, plain_config(), 4000);
  CHECK_EQ(sends(least, 1100, true), 1u);
  CHECK(least.c[0].held());
  joined less(32768, plain_config(), 3999);
  CHECK_EQ(sends(less, 1100, true), 2u);
  CHECK_EQ(last_length(less), 100u);
}

TEST_CASE("tcp: a writer without room for a segment is never kept by a delayed acknowledgment") {
  // The smallest ring that holds, filled with a promise each time. A writer that finds no room
  // for `size` has it one round trip later.
  for (const std::size_t size : {1u, 300u, 700u, 999u, 1000u}) {
    joined h(32768, plain_config(), 4000);
    std::byte buf[4096];
    for (int i = 0; i < 50; ++i) {
      while (h.c[0].writable_bytes() >= size)
        REQUIRE(h.c[0].write(pattern(size, 1), true) == size);
      h.flush(0);
      const instant waits = h.now;
      REQUIRE(h.run_until([&] {
        while (h.c[1].read(buf) > 0) {
        }
        return h.c[0].writable_bytes() >= size;
      }));
      CHECK(h.now - waits < milliseconds(40));
    }
  }
}

TEST_CASE("tcp: a writer that promises more with nearly every write never stands still") {
  for (std::uint64_t seed = 1; seed <= 300; ++seed) {
    std::mt19937_64 dice(seed);
    // The window and the send buffer have room for less than a segment, or for several.
    joined h(seed % 3 == 0 ? 700 : 8192, plain_config(),
             seed % 4 == 0   ? 600
             : seed % 4 == 1 ? 4000
                             : 8192);
    h.w.rng.seed(seed);
    h.w.loss = 0.08;
    h.w.reorder = 0.2;
    const auto data = pattern(40000, static_cast<unsigned>(seed));
    std::vector<std::byte> got;
    std::byte buf[700];
    std::size_t sent = 0;
    // Writes until its buffer is full and then waits for room, as a stack's writer does.
    // run_until ends in false when nobody has anything left to do.
    const bool through = h.run_until([&] {
      while (sent < data.size()) {
        const std::size_t size = std::min<std::size_t>(1 + dice() % 1800, data.size() - sent);
        const bool more = sent + size < data.size() && dice() % 8 != 0;
        const std::size_t taken = h.c[0].write(std::span(data).subspan(sent, size), more);
        sent += taken;
        if (taken < size)
          break;
      }
      h.flush(0);
      while (const std::size_t n = h.c[1].read(buf))
        got.insert(got.end(), buf, buf + n);
      return got.size() >= data.size();
    });
    if (!through)
      std::fprintf(stderr, "seed %llu: %zu of %zu bytes\n", static_cast<unsigned long long>(seed),
                   got.size(), data.size());
    REQUIRE(through);
    CHECK(got == data);
  }
}

TEST_CASE("tcp: what is held leaves room for the next lent write") {
  joined h;
  const auto data = pattern(2600, 5);
  REQUIRE(h.c[0].write_external(data, 0, true));
  h.flush(0);
  CHECK_EQ(h.data_segments[0], 2u);
  REQUIRE(h.run_until([&] { return h.c[0].unsent_or_unacked() == 600; }));
  CHECK(h.c[0].held());
  CHECK(h.c[0].lend_room());
  REQUIRE(h.c[0].write_external(data, 1));
  h.flush(0);
  CHECK_EQ(h.data_segments[0], 6u); // 3200 bytes: 1000, 1000, 1000 and the end
  CHECK_EQ(last_length(h), 200u);
}

TEST_CASE("tcp: promises of more than 65535 bytes in a row still hold the tail alone") {
  joined h;
  std::byte buf[4096];
  std::size_t sent = 0;
  while (sent < 65'600) { // 65,636 at the end: 100 more than 16 bits count
    const std::size_t size = std::min<std::size_t>(4000, 65'636 - sent);
    REQUIRE(h.c[0].write(pattern(size, 1), true) == size);
    sent += size;
    h.flush(0);
    REQUIRE(h.run_until([&] {
      while (h.c[1].read(buf) > 0) {
      }
      return h.c[0].unsent_or_unacked() < 1000;
    }));
  }
  CHECK_EQ(h.c[0].unsent_or_unacked(), 636u);
  CHECK(h.c[0].held());
}

TEST_CASE("tcp: Nagle's algorithm is off unless it is asked for") {
  tcp::config set = test_config();
  set.nodelay = tcp::config{}.nodelay;
  joined h(8192, set);
  for (int i = 0; i < 5; ++i)
    CHECK_EQ(sends(h, 1, false), 1u);
}
