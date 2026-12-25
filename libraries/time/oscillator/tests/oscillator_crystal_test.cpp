#include <algorithm>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <limits>
#include <vector>

#include <vtr/clocksim/clocksim.hpp>
#include <vtr/oscillator/crystal.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using oscillator::crystal;

namespace {
constexpr double no_number = std::numeric_limits<double>::quiet_NaN();
constexpr double infinite = std::numeric_limits<double>::infinity();

timebase::offset ahead(double seconds) { return timebase::ahead(timebase::s(seconds)); }
crystal watch(timebase::fine_duration compared_to, double thermometer = 0.1) {
  return crystal({.kind = oscillator::watch_crystal,
                  .compared_to = compared_to,
                  .thermometer = thermometer});
}

// A place where a clock is for a week: day and night go so far from its usual temperature.
struct place {
  const char* name;
  double celsius, swing;
};

struct count {
  int within = 0, of = 0;
  std::vector<double> at_5; // how far off at 5 C, seconds a day
};

// 200 made-up crystals, each compared every ten minutes for a week with a thermometer that
// jitters by 0.1 K, and how often the true rate was within what the model says, at six
// temperatures.
count week_of_comparisons(double compared_to, const place& where) {
  count held;
  for (std::uint64_t i = 0; i < 200; ++i) {
    clocksim::normal_source normal(i + 1);
    const double right = 10e-6 * normal.normal(), top = 25 + 2.5 * normal.normal();
    const double curve = -0.034e-6 * (1 + 0.1 * normal.normal());
    const auto rate = [&](double celsius) {
      return right + curve * (celsius - top) * (celsius - top);
    };
    clocksim::oscillator wander({.noise = {.q1 = 1e-18, .q2 = 1e-22}}, i + 1000);
    auto clock = watch(timebase::s(compared_to));
    double off = 0, celsius = where.celsius;
    for (int at = 0; at <= 7 * 86'400; at += 600) {
      const double seen = off + wander.phase() + compared_to * normal.normal();
      clock.compare({.at = timebase::s(at),
                     .offset = ahead(seen),
                     .celsius = celsius + 0.1 * normal.normal()});
      celsius = where.celsius + where.swing * std::sin(6.283 * at / 86'400.0);
      off += rate(celsius) * 600;
      wander.step(600);
    }
    for (const double at : {0., 5., 10., 15., 20., 25.}) {
      const auto said = clock.predict(timebase::s(7 * 86'400), at);
      const double wrong = said.rate.fast().fraction() - rate(at) - wander.frequency();
      held.within += std::fabs(wrong) <= said.within.fraction() ? 1 : 0;
      ++held.of;
      if (at == 5)
        held.at_5.push_back(std::fabs(wrong) * 86'400);
    }
  }
  std::sort(held.at_5.begin(), held.at_5.end());
  return held;
}
} // namespace

TEST_CASE("the crystal gives what 50 digits give") {
  struct look {
    double rate, variance;
  };
  struct row {
    double at, off, celsius;
    look looks[3];
  };
  const row rows[] = {
#include "crystal_golden.inc"
  };
  auto clock = watch(timebase::ms(1), 1.5);
  for (const row& each : rows) {
    CHECK(clock.compare(
        {.at = timebase::s(each.at), .offset = ahead(each.off), .celsius = each.celsius}));
    const double degrees[] = {0, 12, 25};
    for (int i = 0; i < 3; ++i) {
      const auto said = clock.predict(timebase::s(each.at + 86'400), degrees[i]);
      const double sigma = std::sqrt(each.looks[i].variance);
      CHECK(std::fabs(said.rate.fast().fraction() - each.looks[i].rate) <= 1e-6 * sigma);
      CHECK(std::fabs(said.within.fraction() - 2 * sigma) <= 1e-6 * sigma);
    }
  }
}

TEST_CASE("the true rate is within what it says 19 times in 20") {
  for (const double compared_to : {10e-6, 1e-3, 50e-3})
    for (const place& where : {place{"9 to 25 C", 17, 8}, place{"a cellar", 12, 0.3},
                               place{"a cellar, always the same", 12, 0}}) {
      const count held = week_of_comparisons(compared_to, where);
      std::printf("comparisons to %.2f ms, %s: %d of %d; at 5 C off by less than %.3f s a day\n",
                  compared_to * 1e3, where.name, held.within, held.of, held.at_5[190]);
      CHECK(held.within >= held.of * 0.94);
    }
}

TEST_CASE("a thermometer that jitters where the temperature stays is allowed for") {
  // With 0 for its jitter the model believes that the rate does not follow the temperature.
  for (const double thermometer : {0.1, 0.0}) {
    clocksim::normal_source normal(3);
    auto clock = watch(timebase::us(10), thermometer);
    const double slow = 0.034e-6 * 13 * 13; // the usual crystal in a cellar at 12 C
    for (int i = 0; i <= 1000; ++i)
      clock.compare({.at = timebase::s(i * 600),
                     .offset = ahead(-slow * i * 600 + 10e-6 * normal.normal()),
                     .celsius = 12 + 0.1 * normal.normal()});
    const auto warm = clock.predict(timebase::s(600'000), 25);
    const double wrong = warm.rate.size().fraction(); // the usual crystal is right there
    CHECK(wrong > 2e-6);
    CHECK_EQ(wrong <= warm.within.fraction(), thermometer > 0);
  }
}

TEST_CASE("a temperature is seen when a comparison had it, to a kelvin") {
  auto clock = watch(timebase::ms(1));
  const auto seen = [&](double celsius) { return clock.predict(timebase::s(5000), celsius).seen; };
  CHECK(!seen(17));
  clock.compare({.at = timebase::s(0), .offset = ahead(0), .celsius = -30}); // no time went by
  CHECK(!seen(-30));
  clock.compare({.at = timebase::s(600), .offset = ahead(0), .celsius = 12});
  CHECK(seen(12));
  CHECK(!seen(-30));
  clock.compare({.at = timebase::s(1200), .offset = ahead(0), .celsius = 20});
  clock.compare({.at = timebase::s(1800), .offset = ahead(0), .celsius = 15});
  CHECK(seen(11));
  CHECK(seen(21));
  CHECK(!seen(10.9));
  CHECK(!seen(21.1));
}

TEST_CASE("without a thermometer it learns the rate and the ageing") {
  auto clock = watch(timebase::ms(1));
  const double rate = 5e-6, ages = 1e-8 / 86'400;
  for (int day = 0; day <= 200; ++day) {
    const double at = day * 86'400.0;
    clock.compare({.at = timebase::s(at), .offset = ahead(rate * at + ages * at * at / 2)});
  }
  const double now = 200 * 86'400.0;
  const auto said = clock.predict(timebase::s(now));
  CHECK(said.seen);
  CHECK(std::fabs(said.rate.fast().fraction() - (rate + ages * now)) < said.within.fraction());
  CHECK(said.within.fraction() < 2e-8);
  const auto later = clock.predict(timebase::s(now + 30 * 86'400.0));
  const double gained = later.rate.fast().fraction() - said.rate.fast().fraction();
  CHECK(std::fabs(gained - 30e-8) < 1e-8);
  CHECK(later.within.fraction() > said.within.fraction());
}

TEST_CASE("before the first two comparisons it knows only the kind") {
  auto clock = watch(timebase::ms(1));
  for (int i = 0; i < 2; ++i) {
    const auto said = clock.predict(timebase::s(0));
    CHECK_EQ(said.rate.fast().fraction(), 0.0);
    CHECK(std::fabs(said.within.fraction() - 60e-6) < 1e-15);
    CHECK(!said.seen);
    const auto cold = clock.predict(timebase::s(0), 15);
    CHECK(std::fabs(cold.rate.slow().fraction() - 3.4e-6) < 1e-15); // a data sheet's curve
    clock.compare({.at = timebase::s(0), .offset = ahead(7)});
  }
}

TEST_CASE("a comparison that cannot be used is left out and counted") {
  auto clock = watch(timebase::ms(1)), same = clock;
  int tried = 0;
  for (int i = 0; i < 100; ++i) {
    const double at = 600.0 * i, off = 3e-6 * at, celsius = 15 + i % 7;
    for (auto* each : {&clock, &same})
      CHECK(each->compare({.at = timebase::s(at), .offset = ahead(off), .celsius = celsius}));
    const auto refused = [&](double when, double how_far, double warm) {
      ++tried;
      return !clock.compare({.at = timebase::s(when), .offset = ahead(how_far), .celsius = warm});
    };
    CHECK(refused(no_number, off, celsius));
    CHECK(refused(infinite, off, celsius));
    CHECK(refused(at + 1, no_number, celsius));
    CHECK(refused(at + 1, infinite, celsius));
    CHECK(refused(at + 1, off, no_number));
    CHECK(refused(at + 1, off, -1000)); // some thermometers' word for nothing
    CHECK(refused(at, off, celsius));   // no time went by
    CHECK(refused(at - 1, off, celsius));
  }
  CHECK_EQ(clock.left_out(), std::uint64_t(tried));
  CHECK_EQ(clock.count(), 100u);
  const auto one = clock.predict(timebase::s(1e5), 5), other = same.predict(timebase::s(1e5), 5);
  CHECK_EQ(one.rate.fast().fraction(), other.rate.fast().fraction());
  CHECK_EQ(one.within.fraction(), other.within.fraction());
}

TEST_CASE("comparisons without an error, and a crystal without a rate, are no configuration") {
  const auto valid = [](const oscillator::crystal_kind& kind, double compared_to,
                        double thermometer = 0.1) {
    return oscillator::crystal_config{.kind = kind,
                                      .compared_to = timebase::s(compared_to),
                                      .thermometer = thermometer}
        .valid();
  };
  const auto kind = oscillator::watch_crystal;
  CHECK(valid(kind, 1e-3));
  CHECK(valid(kind, 1e-3, 0));
  for (const double wrong : {0.0, -1e-3, 1e-200, 1e200, no_number, infinite})
    CHECK(!valid(kind, wrong));
  for (const double wrong : {-0.1, no_number, infinite})
    CHECK(!valid(kind, 1e-3, wrong));

  using timebase::parts;
  using timebase::per_million;
  const auto with = [&](auto field, auto value) {
    auto changed = kind;
    changed.*field = value;
    return valid(changed, 1e-3);
  };
  using oscillator::crystal_kind;
  CHECK(with(&crystal_kind::per_kelvin_spread, parts{}));
  CHECK(with(&crystal_kind::per_kelvin_squared_spread, parts{}));
  CHECK(with(&crystal_kind::per_kelvin_squared, per_million(0.03)));
  CHECK(!with(&crystal_kind::at_room_spread, parts{}));
  CHECK(!with(&crystal_kind::ageing_spread, parts{}));
  CHECK(!with(&crystal_kind::per_kelvin_spread, per_million(-1)));
  CHECK(!with(&crystal_kind::per_kelvin_squared_spread, per_million(-1)));
  CHECK(!with(&crystal_kind::per_kelvin_squared, per_million(no_number)));
  CHECK(!with(&crystal_kind::wanders, estimation::clock_noise{.q1 = -1}));
  CHECK(!with(&crystal_kind::wanders, estimation::clock_noise{.q2 = -1}));
  CHECK(testing::panics([] { watch(timebase::s(0)); }));
}
