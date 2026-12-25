// gpsdo::clock: what it says, what it makes of a board that misbehaves, and its parts. How
// often its `good_to` is true: gpsdo_coverage_test.cpp.
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <set>
#include <string_view>
#include <vector>

#include <vtr/clocksim/bench.hpp>
#include <vtr/gpsdo/clock.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace {

namespace clocksim = vtr::clocksim;
namespace gpsdo = vtr::gpsdo;
using gpsdo::event;
using gpsdo::mode;
using vtr::timebase::instant;
using vtr::timebase::ns;
using vtr::timebase::per_billion;
using vtr::timebase::per_million;
using vtr::timebase::s;
using vtr::timebase::us;

constexpr int hour = 3600;

gpsdo::clock_config usual() {
  return {.quartz = gpsdo::quartz::ovenized,
          .receiver = {.jitter = ns(2.1)},
          .timer_hz = 240'000'000,
          .knob = {.lowest = 0, .highest = 65535, .pull = per_million(0.1)}};
}

// The second that the receiver names, right or wrong by `by`.
instant name(const clocksim::bench& board, int by = 0) {
  return instant::from_seconds(board.truth().seconds() + by);
}
void one_second(gpsdo::clock& clock, clocksim::bench& board, int by = 0) {
  clock.second(
      {.caught = board.caught(), .correction = board.correction(), .name = name(board, by)},
      [&](std::int64_t code) { return board.set_dac(code); });
}
double off(const gpsdo::clock& clock, const clocksim::bench& board) {
  const auto time = clock.time_at(board.count());
  return time ? board.off(*time).ahead().ns() : 1e18;
}
void run(gpsdo::clock& clock, clocksim::bench& board, int until) {
  while (board.seconds() < until && board.next_second())
    one_second(clock, board);
}

} // namespace

TEST_CASE("a day with an outage, a jump and a miscount is told in order, and nothing else") {
  clocksim::bench board({}, 3);
  REQUIRE(board.gps().add_outage({.from = s(4 * hour), .lasting = s(hour)}));
  REQUIRE(board.gps().add_jump({.from = s(8 * hour), .later_by = us(1)}));
  gpsdo::clock clock(usual());
  std::vector<event> told;
  std::vector<mode> modes{mode::warmup};
  while (board.seconds() < 12 * hour && board.next_second()) {
    one_second(clock, board, board.seconds() >= 11 * hour && board.seconds() < 11 * hour + 30);
    const auto now = clock.status();
    if (now.event != event::none && (told.empty() || told.back() != now.event))
      told.push_back(now.event);
    if (now.mode != modes.back())
      modes.push_back(now.mode);
  }
  CHECK(told == (std::vector{event::pulses_stopped, event::pulses_back, event::pulse_refused,
                             event::jumped, event::followed, event::other_name, event::same_name}));
  CHECK(modes ==
        (std::vector{mode::warmup, mode::acquire, mode::lock, mode::holdover, mode::recovery,
                     mode::lock, mode::holdover, mode::recovery, mode::lock}));
  CHECK_EQ(clock.status().seconds, board.seconds() + 1);
  CHECK(std::fabs(off(clock, board) + 1000) < 5); // where the pulse went
}

TEST_CASE("before a pulse and before a name the clock says that it does not know") {
  gpsdo::clock clock(usual());
  std::vector<std::int64_t> set;
  const auto keep = [&](std::int64_t code) { set.push_back(code); };
  clock.second({}, keep);
  clock.second({}, keep);
  CHECK(set == std::vector<std::int64_t>{32767}); // the middle, once
  CHECK(std::isinf(clock.status().good_to.seconds()));
  CHECK(std::isinf(clock.after(s(1)).seconds()));
  CHECK(!clock.time_at(0));
  clock.second({.caught = 1'000}, keep);
  CHECK(!std::isinf(clock.status().good_to.seconds()));
  CHECK(!clock.time_at(1'000));
  clock.second({.caught = 240'001'000, .name = instant::from_seconds(500)}, keep);
  REQUIRE(clock.time_at(240'001'000).has_value());
  CHECK(*clock.time_at(240'001'000) == instant::from_seconds(500));
  CHECK_EQ(set.size(), 1u);
}

TEST_CASE("time_at goes half a turn of the timer to each side") {
  gpsdo::clock clock(usual());
  const auto ignore = [](std::int64_t) {};
  const std::uint64_t start = (std::uint64_t{1} << 32) - 100; // it wraps in the next second
  for (std::uint64_t second = 0; second < 40; ++second)
    clock.second({.caught = (start + second * 240'000'000) & 0xffff'ffff,
                  .name = instant::from_seconds(1000 + static_cast<std::int64_t>(second))},
                 ignore);
  const auto at = [&](std::int64_t counts) { // from the last pulse
    const auto last = static_cast<std::int64_t>(start) + std::int64_t{39} * 240'000'000;
    const auto time = clock.time_at(static_cast<std::uint64_t>(last + counts) & 0xffff'ffff);
    return (*time - instant::from_seconds(1039)).seconds_double();
  };
  CHECK_EQ(at(0), 0.0);
  CHECK(std::fabs(at(240) - 1e-6) < 1e-15);
  CHECK(std::fabs(at(8 * 240'000'000) - 8) < 1e-12);
  CHECK(std::fabs(at(-8 * std::int64_t{240'000'000}) + 8) < 1e-12);
}

TEST_CASE("calls that were missed or made twice do not shift the time") {
  clocksim::bench board({}, 5);
  gpsdo::clock clock(usual());
  run(clock, board, 2 * hour);
  REQUIRE(clock.status().mode == mode::lock);
  for (int i = 0; i < 3; ++i) // the program was busy
    REQUIRE(board.next_second());
  run(clock, board, 2 * hour + 100);
  CHECK(clock.status().mode == mode::lock);
  CHECK(std::fabs(off(clock, board)) < clock.status().good_to.ns());
  one_second(clock, board); // the same second again
  CHECK(std::fabs(off(clock, board)) < clock.status().good_to.ns());
  run(clock, board, 2 * hour + 200);
  CHECK(clock.status().mode == mode::lock);
  CHECK(std::fabs(off(clock, board)) < clock.status().good_to.ns());
}

TEST_CASE("a receiver that keeps to another count of the seconds is believed after a minute") {
  clocksim::bench board({}, 6);
  gpsdo::clock clock(usual());
  run(clock, board, 100);
  int told = 0;
  for (int i = 0; i < 59 && board.next_second(); ++i) {
    one_second(clock, board, 3);
    told += clock.status().event == event::other_name;
    CHECK(std::fabs(off(clock, board)) < 1e6);
  }
  CHECK_EQ(told, 1);
  REQUIRE(board.next_second());
  one_second(clock, board, 3);
  CHECK(clock.status().event == event::renamed);
  CHECK(std::fabs(off(clock, board) - 3e9) < 1e6);
}

TEST_CASE("names that disagree with each other as well do not move the clock") {
  clocksim::bench board({}, 6);
  gpsdo::clock clock(usual());
  run(clock, board, 100);
  for (int i = 0; i < 300 && board.next_second(); ++i) {
    one_second(clock, board, 1 + i % 2);
    CHECK(clock.status().event != event::renamed);
  }
  CHECK(std::fabs(off(clock, board)) < 1e6);
}

TEST_CASE("pulses that stay at another part of the second start the clock again") {
  gpsdo::clock clock(usual());
  const auto ignore = [](std::int64_t) {};
  std::uint64_t count = 0;
  const auto step = [&](std::uint64_t by) {
    count += 240'000'000 + by;
    clock.second({.caught = count & 0xffff'ffff, .name = instant::from_seconds(9)}, ignore);
  };
  for (int i = 0; i < 10; ++i)
    step(0);
  step(100'000'000);
  CHECK(clock.status().event == event::pulse_refused);
  for (int i = 0; i < 58; ++i)
    step(0);
  CHECK(clock.status().event == event::pulse_refused);
  step(0);
  CHECK(clock.status().event == event::started_again);
  CHECK(std::isinf(clock.status().good_to.seconds()));
  CHECK(!clock.time_at(0));
  step(0);
  REQUIRE(clock.time_at(count & 0xffff'ffff).has_value());
  CHECK(*clock.time_at(count & 0xffff'ffff) == instant::from_seconds(9));
  CHECK_EQ(clock.status().refused, 60u);
}

TEST_CASE("a DAC that does not take its code is told of, and does not mislead the clock") {
  clocksim::bench board({}, 8);
  gpsdo::clock clock(usual());
  int refused = 0;
  while (board.seconds() < 3 * hour && board.next_second()) {
    const bool broken = board.seconds() > 2 * hour && board.seconds() < 2 * hour + 600;
    clock.second({.caught = board.caught(), .correction = board.correction(), .name = name(board)},
                 [&](std::int64_t code) { return !broken && board.set_dac(code); });
    refused += clock.status().event == event::dac_refused;
    if (board.seconds() > 2 * hour)
      CHECK(clock.status().mode == mode::lock);
  }
  CHECK(refused > 100);
  CHECK(std::fabs(off(clock, board)) < clock.status().good_to.ns());
}

TEST_CASE("a quartz that is out of the DAC's reach is told of") {
  clocksim::bench_config on_it;
  on_it.quartz.box = {};
  on_it.quartz.runs = vtr::timebase::fast(per_million(0.15));
  clocksim::bench board(on_it, 9);
  gpsdo::clock clock(usual());
  int told = 0;
  while (board.seconds() < 2 * hour && board.next_second()) {
    one_second(clock, board);
    told += clock.status().event == event::dac_at_its_end;
  }
  CHECK_EQ(told, 1);
  CHECK(clock.status().knob_used > 0.99);
  CHECK(clock.status().mode != mode::lock);
  CHECK(clock.status().good_to.ns() > std::fabs(off(clock, board)) * 0.99);
}

TEST_CASE("a good receiver is never refused, also when its error lasts") {
  for (const double lasting : {0.0, 1.0, 3.0})
    for (unsigned seed = 30; seed < 33; ++seed) {
      clocksim::bench_config on_it;
      on_it.receiver.lasting = lasting * 1e-9;
      clocksim::bench board(on_it, seed);
      gpsdo::clock clock(usual());
      run(clock, board, 24 * hour);
      CHECK_EQ(clock.status().refused, 0u);
      CHECK(clock.status().mode == mode::lock);
    }
}

TEST_CASE("a DAC that pulls more or less than its data sheet says locks as fast") {
  // And one that slows the quartz as its code goes up.
  for (const double pull : {0.5, 1.0, 1.6, -1.0}) {
    clocksim::bench_config on_it;
    on_it.quartz.pull = per_million(0.1 * pull);
    clocksim::bench board(on_it, 10);
    auto config = usual();
    config.knob.pull = per_million(pull < 0 ? -0.1 : 0.1);
    gpsdo::clock clock(config);
    int locked = 0;
    while (locked == 0 && board.seconds() < 3 * hour && board.next_second()) {
      one_second(clock, board);
      if (clock.status().mode == mode::lock)
        locked = static_cast<int>(board.seconds());
    }
    CHECK(locked > 0);
    CHECK(locked < 4000);
    run(clock, board, 6 * hour);
    CHECK(std::fabs(off(clock, board)) < clock.status().good_to.ns());
  }
}

TEST_CASE("a TCXO that pulls more than it says keeps the promise, and locks after an outage") {
  auto config = usual();
  config.quartz = gpsdo::quartz::tcxo;
  config.knob.pull = per_million(5);
  for (unsigned seed = 1; seed <= 6; ++seed) {
    clocksim::bench_config on_it{.quartz = clocksim::quartz::tcxo};
    on_it.quartz.pull = per_million(5 * 1.6);
    clocksim::bench board(on_it, seed);
    REQUIRE(board.gps().add_outage({.from = s(3 * hour), .lasting = s(8 * hour)}));
    gpsdo::clock clock(config);
    int outside = 0;
    while (board.seconds() < 3 * hour - 1 && board.next_second()) {
      one_second(clock, board);
      outside += std::fabs(off(clock, board)) > clock.status().good_to.ns();
    }
    CHECK_EQ(outside, 0);
    run(clock, board, 14 * hour);
    CHECK(clock.status().mode == mode::lock);
  }
}

TEST_CASE("a receiver that sends no-numbers for corrections is as good as silent") {
  clocksim::bench board({}, 14);
  gpsdo::clock clock(usual());
  run(clock, board, 2 * hour);
  for (int i = 0; i < 100 && board.next_second(); ++i)
    clock.second({.caught = board.caught(),
                  .correction = s(std::numeric_limits<double>::infinity()),
                  .name = name(board)},
                 [&](std::int64_t code) { return board.set_dac(code); });
  CHECK(clock.status().mode == mode::holdover); // and has not started again
  CHECK_EQ(clock.status().refused, 100u);
  CHECK(std::fabs(off(clock, board)) < clock.status().good_to.ns());
}

TEST_CASE("a correction that is no number, and a pulse far off, are refused one by one") {
  clocksim::bench board({}, 11);
  gpsdo::clock clock(usual());
  run(clock, board, 2 * hour);
  CHECK_EQ(clock.status().refused, 0u);
  REQUIRE(board.next_second());
  const auto set = [&](std::int64_t code) { return board.set_dac(code); };
  clock.second(
      {.caught = board.caught(), .correction = s(std::numeric_limits<double>::quiet_NaN())}, set);
  CHECK_EQ(clock.status().refused, 1u);
  REQUIRE(board.next_second());
  clock.second({.caught = *board.caught() + 100, .correction = board.correction()}, set);
  CHECK(clock.status().event == event::pulse_refused);
  CHECK_EQ(clock.status().refused, 2u);
  run(clock, board, 2 * hour + 60);
  CHECK_EQ(clock.status().refused, 2u);
  CHECK(std::isfinite(clock.status().good_to.seconds()));
}

TEST_CASE("the forecast is what comes") {
  clocksim::bench board({}, 12);
  REQUIRE(board.gps().add_outage({.from = s(4 * hour), .lasting = s(8 * hour)}));
  gpsdo::clock clock(usual());
  run(clock, board, 4 * hour - 1);
  const double forecast = clock.after(s(8 * hour)).ns();
  run(clock, board, 12 * hour - 1);
  CHECK(std::fabs(forecast / clock.status().good_to.ns() - 1) < 0.05);
  CHECK(forecast > 500);
}

TEST_CASE("the time that the pulse is on its way is taken off") {
  auto config = usual();
  config.receiver.cable = ns(50);
  clocksim::bench board({}, 12);
  gpsdo::clock clock(config);
  run(clock, board, 3 * hour);
  // On the bench the pulse is not late, so this clock is early, by the cable.
  CHECK(std::fabs(off(clock, board) - 50) < 5);
}

TEST_CASE("a jump larger than blind_below is noticed, one of a quarter of it is not") {
  for (const double size : {0.25, 1.1}) {
    int noticed = 0;
    for (unsigned seed = 20; seed < 28; ++seed) {
      clocksim::bench board({}, seed);
      gpsdo::clock clock(usual());
      run(clock, board, 5 * hour);
      const double jump = clock.status().blind_below.ns() * size;
      REQUIRE(board.gps().add_jump({.from = s(5 * hour + 1), .later_by = ns(jump)}));
      bool seen = false;
      while (board.seconds() < 5 * hour + 600 && board.next_second()) {
        one_second(clock, board);
        seen = seen || clock.status().event == event::jumped;
      }
      noticed += seen;
    }
    CHECK_EQ(noticed, size > 1 ? 8 : 0);
  }
}

TEST_CASE("a temperature that moves makes the clock promise less") {
  auto config = usual();
  config.quartz = gpsdo::quartz::tcxo;
  config.knob.pull = per_million(5);
  const auto after_an_hour_alone = [&](double kelvin_in_it) {
    clocksim::bench board({.quartz = clocksim::quartz::tcxo}, 13);
    REQUIRE(board.gps().add_outage({.from = s(2 * hour), .lasting = s(hour)}));
    gpsdo::clock clock(config);
    while (board.seconds() < 3 * hour - 1 && board.next_second()) {
      const double part = std::fmax(0, double(board.seconds() - 2 * hour) / hour);
      clock.second({.caught = board.caught(),
                    .correction = board.correction(),
                    .celsius = 25 + kelvin_in_it * part},
                   [&](std::int64_t code) { return board.set_dac(code); });
    }
    return clock.status().good_to.ns();
  };
  CHECK(after_an_hour_alone(10) > 2 * after_an_hour_alone(0));
}

TEST_CASE("a configuration that no clock can have stops the program") {
  auto config = usual();
  CHECK(config.valid());
  config.timer_bits = 29; // it wraps after 2.2 s
  CHECK(!config.valid());
  CHECK(vtr::testing::panics([&] { gpsdo::clock clock(config); }));
  config = usual();
  config.timer_bits = 64;
  CHECK(!config.valid());
  config = usual();
  config.timer_hz = 0;
  CHECK(!config.valid());
  config = usual();
  config.receiver.jitter = ns(0);
  CHECK(!config.valid());
  config = usual();
  config.receiver.lasting = ns(-1);
  CHECK(!config.valid());
  config = usual();
  config.knob.highest = 0;
  CHECK(!config.valid());
}

TEST_CASE("a quartz by its data sheet has the deviations of the data sheet") {
  const auto deviation = [](const gpsdo::quartz& of, double seconds) {
    const auto& w = of.wanders;
    return std::sqrt(w.q1 / seconds + w.q2 * seconds / 3);
  };
  const auto made = gpsdo::quartz::data_sheet({.at_1_s = 2e-12, .at_1000_s = 3e-12});
  CHECK(std::fabs(deviation(made, 1) / 2e-12 - 1) < 1e-2);
  CHECK(std::fabs(deviation(made, 1000) / 3e-12 - 1) < 1e-9);
  CHECK(std::fabs(deviation(gpsdo::quartz::ovenized, 1) / 5e-11 - 1) < 1e-2);
  CHECK(std::fabs(deviation(gpsdo::quartz::ovenized, 1000) / 5e-12 - 1) < 1e-9);
  CHECK(std::fabs(deviation(gpsdo::quartz::tcxo, 10) / 8e-11 - 1) < 1e-9);
  using figures = gpsdo::steadiness_figures;
  CHECK(!figures{.at_1_s = 0.0, .at_1000_s = 1e-12}.valid());
  CHECK(!figures{.at_1_s = 1e-10, .at_1000_s = 3e-12}.valid());
  CHECK(!figures{.at_1_s = std::nan(""), .at_1000_s = 3e-12}.valid());
  CHECK(vtr::testing::panics(
      [] { (void)gpsdo::quartz::data_sheet({.at_1_s = 1e-10, .at_1000_s = 3e-12}); }));
}

TEST_CASE("the search for the error that lasts") {
  gpsdo::lasting_error alternating(2e-9), steady(2e-9), wild(2e-9);
  CHECK_EQ(alternating.found(), 2e-9); // what is not known is not called small
  CHECK_EQ(alternating.believed(), 2e-9);
  for (int i = 0; i < 6 * hour; ++i) {
    alternating.add(i / 4 % 2 ? 2e-9 : -2e-9); // the opposite of four seconds before
    steady.add(3e-9);
    wild.add(1.0);
  }
  CHECK_EQ(alternating.found(), 0.0);
  CHECK(std::fabs(steady.found() / 3e-9 - 1) < 0.05);
  CHECK_EQ(steady.believed() <= steady.found(), true);
  // It grows from here on, and is believed only after half an hour.
  const double before = steady.found();
  for (int i = 0; i < 1799; ++i)
    steady.add(8e-9);
  CHECK(steady.found() > 1.2 * before);
  CHECK(steady.believed() < 1.02 * before);
  CHECK(std::isfinite(wild.found()));
  gpsdo::lasting_error one(2e-9);
  for (int i = 0; i < 40; ++i)
    one.add(i == 10 || i == 14 ? 1.0 : 0.0); // two wild ones
  CHECK(one.found() < 3e-9);
}

TEST_CASE("each event and each mode has its own words") {
  std::set<std::string_view> words;
  for (int i = 0; i <= static_cast<int>(event::dac_at_its_end); ++i)
    words.insert(describe(static_cast<event>(i)));
  for (int i = 0; i <= static_cast<int>(mode::recovery); ++i)
    words.insert(describe(static_cast<mode>(i)));
  CHECK_EQ(words.size(), 18u);
  CHECK(!words.contains("unknown event"));
  CHECK(!words.contains("unknown mode"));
}
