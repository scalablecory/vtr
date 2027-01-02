// The receive window's calculation (vtr/io/receive_window.hpp), case by case and at random
// beside a plain model. What it is worth in an upload: async_io_receive_window_trial.cpp.
#include <algorithm>
#include <cstdint>
#include <vtr/io/receive_window.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using io::receive_window;

namespace {

constexpr std::uint32_t first = receive_window::first_window;
constexpr std::uint32_t mss = 1460;

time::instant at_us(std::int64_t us) { return time::instant{} + time::microseconds(us); }

// A receiver whose peer answers after one round trip, counted from `start` in full.
struct receiver {
  explicit receiver(std::uint64_t from, std::int64_t round_trip_us = 10'000)
      : start(from), came(from), used(from), trip(round_trip_us), window(from, at_us(now)) {}

  void arrive(std::uint64_t bytes) { window.arrived(came += bytes, at_us(now)); }
  void consume(std::uint64_t bytes, std::uint32_t largest = receive_window::most) {
    window.consumed(used += bytes, at_us(now), largest);
  }
  // `rounds` times: the peer sends what it may, `most` at the most, the reader takes it all.
  void stream(int rounds, std::uint64_t most, std::uint32_t largest = receive_window::most) {
    for (int i = 0; i < rounds; ++i) {
      now += trip;
      const std::uint64_t bytes = std::min<std::uint64_t>(window.room(), most);
      arrive(bytes);
      consume(bytes, largest);
      window.offer(at_us(now));
    }
  }

  std::int64_t now = 1'000'000;
  std::uint64_t start, came, used;
  std::int64_t trip;
  receive_window window;
};

} // namespace

TEST_CASE("receive window: it begins with 64 KiB and is 44 bytes large") {
  const receive_window window(1000, at_us(0));
  CHECK_EQ(window.window(), 65536u);
  CHECK_EQ(window.edge(), 66536u);
  CHECK_EQ(window.room(), 65536u);
  CHECK_EQ(window.round_trip().ns, 0);
  CHECK(!window.worth_telling(mss));
  CHECK(sizeof(receive_window) <= 44);
  const receive_window of_http2(0, at_us(0), 65535);
  CHECK_EQ(of_http2.edge(), 65535u);
}

TEST_CASE("receive window: it grows to twice what is consumed in a round trip, and no further") {
  receiver r(0);
  r.stream(2, 1'000'000);
  CHECK(r.window.window() >= 2 * first); // doubles while the window holds the sender back
  r.stream(8, 1'000'000);
  CHECK_EQ(r.window.round_trip().count_us(), 10'000);
  CHECK_EQ(r.window.window(), 2'000'000u);
  r.stream(20, 1'000'000);
  CHECK_EQ(r.window.window(), 2'000'000u);
  CHECK_EQ(r.window.edge(), static_cast<std::uint32_t>(r.used + 2'000'000));
}

TEST_CASE("receive window: a sender that the window doesn't hold back gets no more") {
  receiver r(0);
  r.window.round_trip(time::microseconds(r.trip));
  r.stream(100, first / 2);
  CHECK_EQ(r.window.window(), first);
}

TEST_CASE("receive window: a reader that is slower than the line gets no more") {
  receiver r(0);
  r.window.round_trip(time::microseconds(r.trip));
  for (int i = 0; i < 200; ++i) {
    r.now += r.trip;
    r.arrive(r.window.room());
    r.consume(10'000);
    r.window.offer(at_us(r.now));
  }
  CHECK_EQ(r.window.window(), first);
}

TEST_CASE("receive window: a reader that takes all there is, but rarely, gets no more") {
  receiver r(0);
  r.window.round_trip(time::microseconds(r.trip));
  for (int i = 0; i < 50; ++i) {
    r.now += r.trip;
    r.arrive(r.window.room());
    r.now += 9 * r.trip; // it lies there for nine round trips
    r.consume(r.came - r.used);
    r.window.offer(at_us(r.now));
  }
  CHECK_EQ(r.window.window(), first);
}

TEST_CASE("receive window: a reader that slows down has it go down, and no edge goes back") {
  receiver r(0);
  r.stream(20, 1'000'000);
  REQUIRE(r.window.window() == 2'000'000);
  std::uint32_t edge = r.window.edge();
  for (int i = 0; i < 400; ++i) {
    r.now += r.trip;
    r.arrive(r.window.room());
    r.consume(50'000);
    const std::uint32_t next = r.window.offer(at_us(r.now));
    CHECK(next >= edge);
    edge = next;
  }
  // Not below twice what it takes in a round trip by more than two steps.
  CHECK(r.window.window() <= 100'000u);
  CHECK(r.window.window() >= 76'000u);
  for (int i = 0; i < 400; ++i) { // and never below the first
    r.now += r.trip;
    r.arrive(r.window.room());
    r.consume(1'000);
    r.window.offer(at_us(r.now));
  }
  CHECK_EQ(r.window.window(), first);
}

TEST_CASE("receive window: one stop of the reader costs it one step") {
  receiver r(0);
  r.stream(20, 1'000'000);
  r.now += r.trip;
  r.arrive(r.window.room());
  r.now += 1'000'000;
  r.consume(16'384);
  CHECK_EQ(r.window.window(), 2'000'000u); // it had read all when the round began
  r.now += 1'000'000;
  r.consume(16'384);
  CHECK_EQ(r.window.window(), 1'750'000u);
}

TEST_CASE("receive window: after a quiet time it begins again, and the edge stays") {
  receiver r(0);
  r.stream(20, 1'000'000);
  const std::uint32_t edge = r.window.edge();
  r.now += 1'000'000; // not longer than the quiet time
  r.arrive(1);
  CHECK_EQ(r.window.window(), 2'000'000u);
  r.consume(1);
  r.now += 1'000'001;
  r.arrive(1);
  CHECK_EQ(r.window.window(), first);
  CHECK_EQ(r.window.edge(), edge);
  r.consume(1);
  CHECK_EQ(r.window.offer(at_us(r.now)), edge);
  CHECK(!r.window.worth_telling(mss));
}

TEST_CASE("receive window: it is not quiet while bytes lie unread, nor within four round trips") {
  receiver r(0);
  r.stream(20, 1'000'000);
  r.arrive(2);
  r.now += 5'000'000;
  r.arrive(1);
  CHECK_EQ(r.window.window(), 2'000'000u);

  receiver far(0, 600'000);
  far.stream(20, 1'000'000);
  far.arrive(7); // so that it doesn't stand at an edge
  far.consume(7);
  REQUIRE(far.window.window() == 2'000'000);
  far.now += 2'400'000;
  far.arrive(1);
  CHECK_EQ(far.window.window(), 2'000'000u);
  far.consume(1);
  far.now += 2'400'004;
  far.arrive(1);
  CHECK_EQ(far.window.window(), first);
}

TEST_CASE("receive window: a pause isn't taken for a round trip after a quiet time") {
  receiver r(0);
  r.arrive(first);
  r.consume(first);
  r.window.offer(at_us(r.now));
  r.now += 3'000'000;
  r.arrive(1000); // beyond the first edge, but the peer had been silent
  CHECK_EQ(r.window.round_trip().ns, 0);
}

TEST_CASE("receive window: a program's largest window holds, also when it is lowered") {
  receiver r(0);
  r.stream(20, 1'000'000, 300'000);
  CHECK_EQ(r.window.window(), 300'000u);
  const std::uint32_t edge = r.window.edge();
  r.stream(1, 1000, 20'000);
  CHECK_EQ(r.window.window(), 20'000u);
  CHECK_EQ(r.window.edge(), edge);
  r.stream(30, 1'000'000, 20'000);
  CHECK_EQ(r.window.edge(), static_cast<std::uint32_t>(r.used + 20'000));
}

TEST_CASE("receive window: two segments or half the window are worth a packet") {
  receiver r(0);
  r.arrive(10'000);
  r.consume(2 * mss - 1);
  CHECK(!r.window.worth_telling(mss));
  r.consume(1);
  CHECK(r.window.worth_telling(mss));
  r.window.offer(at_us(r.now));
  CHECK(!r.window.worth_telling(mss));

  receiver small(0);
  small.consume(0, 2000);
  small.arrive(first);
  small.consume(first - 2000 + 999, 2000); // what was offered is used up, and 999 more
  CHECK(!small.window.worth_telling(mss));
  small.consume(1, 2000);
  CHECK(small.window.worth_telling(mss));
}

TEST_CASE("receive window: the numbers of TCP wrap") {
  for (const std::uint64_t start : {0xffff'ffffULL, 0xffff'0000ULL, 0x7fff'ffffULL, 0ULL}) {
    receiver r(start);
    r.stream(6000, 1'000'000); // 6 GB: past each end
    CHECK_EQ(r.window.window(), 2'000'000u);
    CHECK_EQ(r.window.edge(), static_cast<std::uint32_t>(r.used + 2'000'000));
    CHECK_EQ(r.window.edge(r.used), r.used + 2'000'000);
    CHECK_EQ(r.window.edge(r.window.edge(r.used) + 5), r.used + 2'000'000); // from beyond it
  }
}

TEST_CASE("receive window: no edge lies beyond QUIC's last offset") {
  constexpr std::uint64_t last = (std::uint64_t{1} << 62) - 1;
  receiver r(last - first - 10);
  CHECK_EQ(r.window.edge(r.used), last - 10);
  r.arrive(5000);
  r.consume(5000);
  r.window.offer(at_us(r.now));
  CHECK_EQ(r.window.edge(r.used), last);
}

TEST_CASE("receive window: it stops at 2^30, whatever the line") {
  receiver r(0);
  r.stream(40, receive_window::most);
  CHECK_EQ(r.window.window(), receive_window::most);
  r.stream(40, receive_window::most);
  CHECK_EQ(r.window.window(), receive_window::most);
  CHECK_EQ(r.window.edge(r.used), r.used + receive_window::most);
  r.stream(5, receive_window::most, 0xffff'ffff); // a program's limit beyond it, too
  CHECK_EQ(r.window.window(), receive_window::most);
}

TEST_CASE("receive window: the shortest time from an edge to a byte beyond the last one counts") {
  receiver r(0);
  r.arrive(10'000);
  r.consume(10'000);
  r.window.offer(at_us(r.now)); // measured from here
  r.now += 30'000;
  r.arrive(first - 10'000); // up to the first edge, not beyond
  CHECK_EQ(r.window.round_trip().ns, 0);
  r.consume(first - 10'000);
  r.window.offer(at_us(r.now)); // not from here
  r.now += 5'000;
  r.arrive(1);
  CHECK_EQ(r.window.round_trip().count_us(), 35'000);
  r.stream(3, 1'000'000);
  CHECK_EQ(r.window.round_trip().count_us(), 10'000);
}

TEST_CASE("receive window: a sender that pauses on its way doesn't look farther away") {
  receiver r(0);
  r.stream(10, 200'000);
  REQUIRE(r.window.round_trip().count_us() == 10'000);
  r.stream(1, 7'000); // from here on no pause begins at an edge
  for (int i = 0; i < 20; ++i) {
    r.now += 300'000;
    r.stream(1, 200'000);
  }
  CHECK_EQ(r.window.round_trip().count_us(), 10'000);
}

TEST_CASE("receive window: a path that grows longer is found, twice as long at a time") {
  receiver r(0);
  r.stream(10, receive_window::most);
  REQUIRE(r.window.round_trip().count_us() == 10'000);
  r.trip = 70'000;
  r.stream(1, receive_window::most);
  CHECK_EQ(r.window.round_trip().count_us(), 20'000);
  r.stream(6, receive_window::most);
  CHECK_EQ(r.window.round_trip().count_us(), 70'000);
}

TEST_CASE(
    "receive window: a sender that reaches the edge in two bursts doesn't look farther away") {
  receiver r(0);
  r.stream(40, 1'000'000); // the window is twice each burst, so every second one ends at an edge
  CHECK_EQ(r.window.window(), 2'000'000u);
  CHECK_EQ(r.window.round_trip().count_us(), 10'000);
}

TEST_CASE("receive window: no stop before the byte beyond, no longer round trip") {
  receiver r(0);
  r.window.round_trip(time::microseconds(r.trip));
  // The sender is slow and steady: it reaches the edge exactly, after 40 ms, without a stop.
  r.arrive(first - 40'000);
  r.consume(first - 40'000);
  r.window.offer(at_us(r.now));
  for (int i = 0; i < 5; ++i) {
    r.now += 10'000;
    r.arrive(10'000);
  }
  CHECK_EQ(r.window.round_trip().count_us(), 10'000);
}

TEST_CASE("receive window: the protocol's own round trip counts where it is shorter") {
  receiver r(0);
  r.stream(3, 1'000'000);
  REQUIRE(r.window.round_trip().count_us() == 10'000);
  r.window.round_trip(time::milliseconds(4));
  CHECK_EQ(r.window.round_trip().count_us(), 4'000);
  r.window.round_trip(time::milliseconds(6));
  CHECK_EQ(r.window.round_trip().count_us(), 4'000);
  r.window.round_trip(time::nanoseconds(0));
  CHECK_EQ(r.window.round_trip().count_us(), 1);
}

TEST_CASE("receive window: what waits behind a missing byte takes up no reader's window") {
  receiver r(0);
  r.window.round_trip(time::microseconds(r.trip));
  // In every round trip half of the window can be read, and the rest waits for a byte.
  for (int i = 0; i < 12; ++i) {
    r.now += r.trip;
    r.came += r.window.room();
    const std::uint64_t whole = r.used + (r.came - r.used) / 2;
    r.window.arrived(r.came, whole, at_us(r.now));
    r.consume(whole - r.used);
    r.window.offer(at_us(r.now));
  }
  CHECK(r.window.window() >= 1'000'000u);
}

TEST_CASE("receive window: a peer that sends beyond the edge has no room left") {
  receiver r(0);
  r.arrive(first + 5000);
  CHECK_EQ(r.window.room(), 0u);
  CHECK_EQ(r.window.edge(), first);
  r.consume(first + 5000);
  r.window.offer(at_us(r.now));
  CHECK_EQ(r.window.room(), first);
}

TEST_CASE("receive window: bytes that trickle for hours don't make a round trip of hours") {
  receiver r(0);
  r.arrive(10);
  r.consume(10);
  r.window.offer(at_us(r.now));
  for (int i = 0; i < 5000; ++i) { // 0.9 s each, 75 minutes: the clock's 32 bits wrap
    r.now += 900'000;
    r.arrive(1);
    r.consume(1);
  }
  CHECK_EQ(r.window.round_trip().ns, 0);
  r.window.offer(at_us(r.now));
  r.stream(3, 1'000'000);
  CHECK_EQ(r.window.round_trip().count_us(), 10'000);

  // The first edge is passed a millisecond after the clock has gone round once.
  receiver once(0);
  once.arrive(10);
  once.consume(10);
  once.window.offer(at_us(once.now));
  const std::int64_t round = (std::int64_t{1} << 32) + 1000;
  for (int i = 0; i < round / 900'000; ++i) {
    once.now += 900'000;
    once.arrive(1);
    once.consume(1);
  }
  once.now += round % 900'000;
  once.arrive(once.window.room());
  CHECK_EQ(once.window.round_trip().ns, 0);
}

TEST_CASE("receive window: a long pause before the edge, and one burst past it, is no distance") {
  receiver r(0);
  r.window.round_trip(time::microseconds(r.trip));
  r.arrive(20'000);
  r.consume(20'000);
  r.window.offer(at_us(r.now)); // measured up to the first edge, at 65,536
  r.now += 10'000;
  r.arrive(30'000);
  r.now += 300'000;
  r.arrive(20'000);
  CHECK_EQ(r.window.round_trip().count_us(), 10'000);
}

namespace {

// The same calculation said plainly: numbers that never wrap, and each thing with a name.
// Leaves out: times beyond half an hour, and amounts of 2^29 and more in a round trip (above).
struct plain_window {
  std::int64_t used, whole, came, edge, size = first;
  std::int64_t round_trip = 0, last;
  std::int64_t round_from, round_at;
  bool measuring = false;
  std::int64_t measured_edge = 0, measured_at = 0;

  plain_window(std::int64_t start, std::int64_t t)
      : used(start), whole(start), came(start), edge(start + first), last(t), round_from(start),
        round_at(t) {}

  void arrived(std::int64_t end, std::int64_t whole_end, std::int64_t t) {
    whole = whole_end;
    if (end <= came)
      return;
    const std::int64_t pause = t - last;
    if (came == used && pause > 1'000'000 && pause / 4 > round_trip) {
      size = std::min<std::int64_t>(size, first);
      measuring = false;
      round_from = came;
      round_at = t;
    } else if (measuring && end > measured_edge) {
      const std::int64_t taken = std::max<std::int64_t>(t - measured_at, 1);
      if (round_trip == 0 || taken < round_trip)
        round_trip = taken;
      else if (came == measured_edge && pause > taken / 2)
        round_trip = std::min(taken, round_trip * 2);
      measuring = false;
    }
    came = end;
    last = t;
  }
  void consumed(std::int64_t end, std::int64_t t, std::int64_t largest) {
    used = end;
    last = t;
    const std::int64_t taken = t - round_at;
    if (round_trip != 0 && taken >= round_trip) {
      const std::int64_t within = used - round_from;
      if (within < 0 && size > first && edge <= used + size)
        size = std::max<std::int64_t>(first, size - size / 8);
      if (within >= 0)
        size = std::max(size,
                        2 * (within * round_trip / std::max(taken, round_trip)) + (came - whole));
      round_from = whole;
      round_at = t;
    }
    size = std::min(size, largest);
  }
  void offer(std::int64_t t) {
    if (used + size <= edge)
      return;
    if (!measuring) {
      measuring = true;
      measured_edge = edge;
      measured_at = t - t % 2;
    }
    edge = used + size;
  }
};

struct dice {
  explicit dice(std::uint64_t seed) : source(seed) {}
  std::int64_t below(std::int64_t n) {
    std::uint64_t v = 0;
    (void)source.fill(std::as_writable_bytes(std::span(&v, 1)));
    return static_cast<std::int64_t>(v % static_cast<std::uint64_t>(n));
  }
  random::seeded_source source;
};

// Returns how many rounds the window grew in, so that the test sees that it was there.
int live(std::uint64_t seed) {
  dice roll(seed);
  constexpr std::int64_t starts[] = {0, 0xffff'ffff, 0x7fff'0000, (std::int64_t{1} << 62) - 70'000,
                                     (std::int64_t{1} << 40) + 0xffff'fff0};
  const std::int64_t start = starts[roll.below(5)];
  constexpr std::int64_t steps[] = {10, 1'000, 50'000};
  const std::int64_t step = steps[roll.below(3)];
  const std::int64_t piece = std::int64_t{1000} << roll.below(12);
  const std::int64_t reads = std::int64_t{1000} << roll.below(12);
  const bool loses = roll.below(2) == 0;
  std::int64_t t = 0xffff'0000 - roll.below(100'000'000); // the clock wraps on the way
  receive_window window(static_cast<std::uint64_t>(start), at_us(t));
  plain_window plain(start, t);
  std::int64_t largest = receive_window::most, earned = first;
  int grown = 0;
  for (int i = 0; i < 2000; ++i) {
    t += roll.below(200) == 0 ? roll.below(3'000'000) : roll.below(step);
    const std::int64_t size_before = plain.size, edge_before = plain.edge;
    if (roll.below(2) == 0) {
      const std::int64_t end = std::min(plain.edge, plain.came + roll.below(piece));
      const std::int64_t whole =
          loses && roll.below(4) != 0 ? plain.whole + (end - plain.whole) / 2 : end;
      window.arrived(static_cast<std::uint64_t>(end), static_cast<std::uint64_t>(whole), at_us(t));
      plain.arrived(end, whole, t);
    } else {
      if (roll.below(500) == 0)
        largest = roll.below(2) == 0 ? receive_window::most : 30'000;
      const std::int64_t end = std::min(plain.whole, plain.used + roll.below(reads));
      // No more than twice what it has read since the round began, and what waits for a gap.
      earned = std::max(earned, 2 * (end - plain.round_from) + plain.came - plain.whole);
      window.consumed(static_cast<std::uint64_t>(end), at_us(t),
                      static_cast<std::uint32_t>(largest));
      plain.consumed(end, t, largest);
      CHECK(window.window() <= largest);
    }
    if (window.worth_telling(mss) || roll.below(10) == 0) {
      window.offer(at_us(t));
      plain.offer(t);
    }
    grown += plain.size > size_before ? 1 : 0;
    REQUIRE(static_cast<std::int64_t>(window.window()) == plain.size);
    REQUIRE(window.round_trip().count_us() == plain.round_trip);
    REQUIRE(window.edge() == static_cast<std::uint32_t>(plain.edge));
    REQUIRE(window.edge(static_cast<std::uint64_t>(plain.used)) ==
            std::min(static_cast<std::uint64_t>(plain.edge), receive_window::last_offset));
    REQUIRE(window.room() == plain.edge - plain.came);
    REQUIRE(plain.edge >= edge_before);
    REQUIRE(plain.edge <= std::max(edge_before, plain.used + earned));
  }
  return grown;
}

} // namespace

TEST_CASE("receive window: at random it does what the plain calculation does") {
  int grown = 0, lives = 0;
  for (std::uint64_t seed = 1; seed <= 300; ++seed) {
    const int times = live(seed);
    grown += times;
    lives += times != 0 ? 1 : 0;
  }
  CHECK(grown > 300);
  CHECK(lives > 100);
}
