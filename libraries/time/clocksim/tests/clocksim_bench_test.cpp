// The bench (bench.hpp): what its receiver sends, read back by nmea's receiver, its timer
// and its DAC, and off() against the quartz's own phase.
#include <cmath>
#include <cstdint>
#include <string>

#include <vtr/clocksim/bench.hpp>
#include <vtr/nmea/receiver.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/timebase/text.hpp>

using namespace vtr;
using clocksim::bench;
using timebase::days_from_civil, timebase::duration, timebase::instant, timebase::leap_table;
using timebase::ms, timebase::per_million, timebase::s;

namespace {
// A quartz that is right, and a receiver without an error.
constexpr clocksim::bench_config perfect{
    .quartz = {.pull = per_million(1)},
    .receiver = {.clock_period = 1e-12, .clock_y = 0, .noise = 0, .reports_qerr = false}};
} // namespace

TEST_CASE("clocksim bench: a timer without speed or bits, or a DAC upside down, stops it") {
  CHECK(vtr::testing::panics([] { bench board({.timer_hz = 0}, 1); }));
  CHECK(vtr::testing::panics([] { bench board({.timer_hz = NAN}, 1); }));
  CHECK(vtr::testing::panics([] { bench board({.timer_bits = 0}, 1); }));
  CHECK(vtr::testing::panics([] { bench board({.timer_bits = 65}, 1); }));
  CHECK(vtr::testing::panics([] { bench board({.quartz = {.lowest = 2, .highest = 1}}, 1); }));
  CHECK(clocksim::bench_config{}.valid());
}

TEST_CASE("clocksim bench: nmea reads the time and the place that the receiver sends") {
  bench board({}, 1);
  board.stop_after(s(5));
  nmea::receiver gps({.released = {2026, 12, 1}});
  int seconds = 0;
  while (board.next_second()) {
    CHECK(gps.feed(board.received(), board.now()));
    const auto name = gps.second(board.now());
    REQUIRE(name.has_value());
    CHECK_EQ(timebase::format_tai(*name).view(),
             "2026-12-24 12:00:3" + std::to_string(7 + seconds));
    const auto at = gps.position(board.now());
    REQUIRE(at.has_value());
    CHECK(std::fabs(at->latitude - 51.4778) < 1e-4);
    ++seconds;
    if (seconds == 3)
      break; // 12:00:39 TAI
  }
  CHECK_EQ(seconds, 3);
  CHECK_EQ(gps.counters().bad_checksum, 0u);
}

TEST_CASE("clocksim bench: it stops when it is told, and counts its seconds from 0") {
  bench board({}, 1);
  board.stop_after(s(10));
  std::int64_t last = -1;
  while (board.next_second())
    CHECK_EQ(board.seconds(), ++last);
  CHECK_EQ(last, 10);
  CHECK(!board.next_second());
}

TEST_CASE("clocksim bench: without the sky there is no pulse and no fix, and then both") {
  bench board({}, 1);
  REQUIRE(board.gps().add_outage({.from = s(3), .lasting = s(4)}));
  nmea::receiver gps({.released = {2026, 12, 1}, .keeps_for = ms(900)});
  for (int second = 0; second < 10; ++second) {
    REQUIRE(board.next_second());
    gps.feed(board.received(), board.now());
    const bool sky = second < 3 || second >= 7;
    CHECK_EQ(board.received().find(",V,") == std::string_view::npos, sky);
    CHECK_EQ(board.caught().has_value(), sky);
    CHECK_EQ(board.correction().has_value(), sky);
    CHECK_EQ(gps.position(board.now()).has_value(), sky);
    CHECK_EQ(gps.second(board.now()).has_value(), sky);
  }
}

TEST_CASE("clocksim bench: a miscounted second is in the name and not in the pulse") {
  bench board(perfect, 1);
  board.gps().miscount({.from = s(3), .lasting = s(4), .by = -1});
  std::int64_t first = 0;
  for (int second = 0; second < 10; ++second) {
    REQUIRE(board.next_second());
    nmea::receiver gps({.released = {2026, 12, 1}}); // a new one, which has no opinion
    gps.feed(board.received(), board.now());
    const auto name = gps.second(board.now());
    REQUIRE(name.has_value());
    if (second == 0)
      first = name->seconds();
    CHECK_EQ(name->seconds() - first, second - (second >= 3 && second < 7 ? 1 : 0));
    CHECK_EQ(*board.caught(), (240'000'000ull * static_cast<unsigned>(second)) & 0xffffffffu);
  }
}

TEST_CASE("clocksim bench: the leap second comes when it is told, as 23:59:60") {
  bench board({}, 1);
  board.gps().leap_second_at(s(5));
  leap_table table = leap_table::builtin();
  REQUIRE(table.add(days_from_civil(2027, 1, 1) * 86400, 38).has_value());
  nmea::receiver knows({.released = {2026, 12, 1}, .leap_seconds = &table});
  std::int64_t before = 0;
  for (int second = 0; second < 8; ++second) {
    REQUIRE(board.next_second());
    CHECK_EQ(board.received().find(",235960,") != std::string_view::npos, second == 5);
    CHECK_EQ(board.received().find(",000000,") != std::string_view::npos, second == 6);
    knows.feed(board.received(), board.now());
    const auto name = knows.second(board.now());
    REQUIRE(name.has_value());
    if (second > 0) // in TAI nothing happens
      CHECK_EQ(name->seconds() - before, 1);
    before = name->seconds();
  }
}

TEST_CASE("clocksim bench: the DAC pulls the quartz from the next second on, within its range") {
  bench board(perfect, 1);
  CHECK(!board.set_dac(-1));
  CHECK(!board.set_dac(65536));
  REQUIRE(board.next_second());
  REQUIRE(board.next_second()); // the DAC is in the middle
  CHECK_EQ(board.quartz().phase(), 0.0);
  CHECK(board.set_dac(65535));
  REQUIRE(board.next_second());
  CHECK(std::fabs(board.quartz().offset().ahead().us() - 1) < 1e-9);
  CHECK(!board.set_dac(70000)); // stays at 65535
  REQUIRE(board.next_second());
  CHECK(std::fabs(board.quartz().offset().ahead().us() - 2) < 1e-9);
}

TEST_CASE("clocksim bench: off() is a clock's error, finer than a step of its timer") {
  auto config = perfect;
  config.quartz.pull = per_million(1.00302);
  bench board(config, 1);
  CHECK(board.set_dac(65535));
  for (int second = 0; second <= 100; ++second)
    REQUIRE(board.next_second());
  // A clock that takes the timer for right is ahead by what the quartz is: 100.302 us, a
  // time that is 24,072.48 steps of the timer.
  const auto start = instant::from_seconds(days_from_civil(2026, 12, 24) * 86400 + 43237);
  const std::uint64_t counts = 24'000'024'072; // wrapped, it is what count() says
  CHECK_EQ(board.count(), counts & 0xffffffffu);
  const auto said = start + duration::ratio(static_cast<std::int64_t>(counts), 240'000'000);
  CHECK(std::fabs(board.off(said).ahead().us() - 100.302) < 1e-4);
  CHECK(std::fabs(board.off(said + duration::nanoseconds(-100'305)).behind().ns() - 3) < 0.1);
}

TEST_CASE("clocksim bench: count_after() is the timer a while after the second, wrapped") {
  auto config = perfect;
  config.quartz.pull = per_million(1.00302);
  bench board(config, 1);
  CHECK(board.set_dac(65535)); // 100.302 ppm fast
  for (int second = 0; second <= 100; ++second)
    REQUIRE(board.next_second());
  // 0.25 s are 60,000,000 steps: the quartz's rate within the second is left out, as it says.
  const std::uint64_t counts = 24'000'024'072 + 60'000'000;
  CHECK_EQ(board.count_after(timebase::ms(250)), counts & 0xffffffffu);
  CHECK_EQ(board.count_after(timebase::s(0)), board.count());
}

TEST_CASE("clocksim bench: the correction takes the receiver's own steps out") {
  bench board(
      {.quartz = {}, .receiver = {.noise = 0, .qerr_noise = 0}, .timer_hz = 1e12, .timer_bits = 64},
      1);
  double widest = 0;
  for (int second = 0; second < 200; ++second) {
    REQUIRE(board.next_second());
    const double late = static_cast<double>(*board.caught()) / 1e12 - second;
    widest = std::fmax(widest, late);
    CHECK(std::fabs(late + board.correction()->seconds()) < 0.05e-9);
  }
  CHECK(widest > 5e-9); // the steps are 8 ns
}
