// The loops and knobs that take names and units: clock_steering, controller, knob and
// between_steps, each against the class below it or a sum done by hand.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

#include <vtr/clocksim/clocksim.hpp>
#include <vtr/servo/between_steps.hpp>
#include <vtr/servo/clock_steering.hpp>
#include <vtr/servo/controller.hpp>
#include <vtr/servo/knob.hpp>
#include <vtr/servo/pi.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using timebase::ahead, timebase::behind, timebase::fast, timebase::slow;
using timebase::ms, timebase::per_billion, timebase::per_million, timebase::s;

namespace {
constexpr double no_number = std::numeric_limits<double>::quiet_NaN();
constexpr servo::clock_steering_config usual{.time_constant = s(30), .at_most = per_million(500)};

// A clock that is `off` and gains `own` each second.
struct plain_clock {
  double off, own;
  void run(timebase::rate change, double seconds) {
    off += (own + change.fast().fraction()) * seconds;
  }
};
} // namespace

TEST_CASE("servo steering: short of its limit a clock's loop is pi_controller") {
  servo::clock_steering steer(usual);
  servo::pi_controller same(servo::pi_gains::from_time_constant(30), -500e-6, 500e-6, 1);
  plain_clock clock{-0.005, -20e-6};
  for (int second = 0; second < 900; ++second) {
    const double change = same.update(0 - clock.off, 1);
    const auto rate = steer.update(behind(s(-clock.off)), s(1));
    CHECK(std::fabs(rate.fast().fraction() - change) < 1e-17);
    CHECK_EQ(rate, steer.steered());
    CHECK(!steer.at_limit());
    clock.run(rate, 1);
  }
  CHECK(std::fabs(clock.off) < 1e-10);
  CHECK(std::fabs(steer.steered().fast().per_million() - 20) < 1e-3);
  CHECK(std::fabs(steer.holds().fast().per_million() - 20) < 1e-3);
}

TEST_CASE("servo steering: one wild measurement, or a minute of them, is not learned from") {
  servo::clock_steering steer(usual);
  steer.start_from(fast(per_million(20)));
  CHECK(steer.update(behind(s(1)), s(1)).fast() == per_million(500));
  for (int second = 0; second < 60; ++second)
    steer.update(behind(s(1)), s(1));
  CHECK_EQ(steer.update(behind(s(0)), s(1)), steer.holds());
  CHECK(std::fabs(steer.steered().fast().per_million() - 20) < 1e-9);
  steer.update(ahead(s(1)), s(1));
  steer.update(behind(s(0)), s(1));
  CHECK(std::fabs(steer.steered().fast().per_million() - 20) < 1e-9);
}

// The loop holds 500 ppm and hears that this is a little too much: it is at the limit, and
// must still learn the way back.
TEST_CASE("servo steering: at the limit the way back is learned") {
  servo::clock_steering steer(usual);
  steer.start_from(fast(per_million(600)));
  CHECK_EQ(steer.holds().fast().fraction(), per_million(500).fraction());
  steer.update(ahead(ms(1)), s(1));
  CHECK(steer.holds().fast() < per_million(499));
}

TEST_CASE("servo steering: a clock that is ahead is slowed, and one that is behind is not") {
  servo::clock_steering steer(usual);
  CHECK(steer.update(ahead(ms(1)), s(1)).slow() > per_million(1));
  servo::clock_steering other(usual);
  CHECK(other.update(behind(ms(1)), s(1)).fast() > per_million(1));
}

TEST_CASE("servo steering: the time at the limit is counted, and begins again") {
  servo::clock_steering steer(usual);
  CHECK(!steer.at_limit());
  steer.update(behind(s(1)), s(1));
  CHECK(steer.at_limit());
  CHECK_EQ(steer.at_limit_for().seconds(), 0.0); // it has only now got there
  steer.update(behind(s(1)), s(1));
  steer.update(behind(s(1)), s(2.5));
  CHECK_EQ(steer.at_limit_for().seconds(), 3.5);
  steer.update(behind(s(0)), s(1));
  CHECK(!steer.at_limit());
  CHECK_EQ(steer.at_limit_for().seconds(), 0.0);
  steer.update(ahead(s(1)), s(1)); // the other limit counts as well
  steer.update(ahead(s(1)), s(1));
  CHECK_EQ(steer.at_limit_for().seconds(), 1.0);
}

TEST_CASE("servo steering: what is no number is counted and changes nothing") {
  servo::clock_steering steer(usual);
  const auto held = steer.update(behind(ms(1)), s(1));
  CHECK_EQ(steer.update(behind(s(no_number)), s(1)), held);
  CHECK_EQ(steer.update(behind(ms(1)), s(no_number)), held);
  CHECK_EQ(steer.update(behind(ms(1)), s(-1)), held);
  CHECK_EQ(steer.update(ahead(s(HUGE_VAL)), s(1)), held);
  CHECK_EQ(steer.refused(), 4u);
  servo::clock_steering other(usual);
  other.update(behind(ms(1)), s(1));
  CHECK_EQ(steer.update(behind(ms(1)), s(1)), other.update(behind(ms(1)), s(1)));
}

// Measurements a hundred time constants apart: pi_controller alone runs away.
TEST_CASE("servo steering: a loop that hears rarely comes to rest too") {
  for (const double every : {1.0, 10.0, 30.0, 100.0, 3000.0}) {
    servo::clock_steering steer(usual);
    plain_clock clock{-0.040, -20e-6};
    double furthest = 0;
    for (int i = 0; i < 900; ++i) {
      clock.run(steer.update(behind(s(-clock.off)), s(every)), every);
      if (i > 800)
        furthest = std::fmax(furthest, std::fabs(clock.off));
    }
    CHECK(furthest < 1e-6);
  }
}

TEST_CASE("servo steering: after ten silent minutes the loop goes on with what it learned") {
  servo::clock_steering steer(usual);
  plain_clock clock{0, -20e-6};
  for (int second = 0; second < 600; ++second)
    clock.run(steer.update(behind(s(-clock.off)), s(1)), 1);
  clock.off = -0.001; // while nobody measured
  steer.update(behind(ms(1)), s(600));
  double past = 0;
  for (int second = 0; second < 600; ++second) {
    clock.run(steer.update(behind(s(-clock.off)), s(1)), 1);
    past = std::fmax(past, clock.off);
  }
  CHECK(past < 0.25e-3); // a loop of this kind goes past by a fifth
  CHECK(std::fabs(clock.off) < 1e-8);
}

TEST_CASE("servo steering: another time constant keeps what was learned") {
  servo::clock_steering steer(usual);
  plain_clock clock{0, -20e-6};
  for (int second = 0; second < 900; ++second)
    clock.run(steer.update(behind(s(-clock.off)), s(1)), 1);
  steer.set_time_constant(s(1000));
  double furthest = 0;
  for (int second = 0; second < 5000; ++second) {
    clock.run(steer.update(behind(s(-clock.off)), s(1)), 1);
    furthest = std::fmax(furthest, std::fabs(clock.off));
  }
  CHECK(furthest < 1e-9);
  // And it is the calm one now: 1 ms moves it by 2 zeta / T of that.
  const double before = steer.steered().fast().fraction();
  const double step = steer.update(behind(ms(1)), s(1)).fast().fraction() - before;
  CHECK(std::fabs(step - 1e-3 * (std::sqrt(2.0) / 1000 + 1e-6)) < 1e-9);
}

TEST_CASE("servo steering: a rate that is known from before need not be learned") {
  servo::clock_steering steer(usual);
  steer.start_from(fast(per_million(20)));
  CHECK(std::fabs(steer.steered().fast().per_million() - 20) < 1e-9);
  plain_clock clock{0, -20e-6};
  for (int second = 0; second < 100; ++second) {
    clock.run(steer.update(behind(s(-clock.off)), s(1)), 1);
    CHECK(std::fabs(clock.off) < 1e-12);
  }
}

TEST_CASE("servo steering: a configuration that cannot be stops the program") {
  using config = servo::clock_steering_config;
  CHECK(!(config{.time_constant = s(0), .at_most = per_million(1)}.valid()));
  CHECK(!(config{.time_constant = s(no_number), .at_most = per_million(1)}.valid()));
  CHECK(!(config{.time_constant = s(1), .at_most = per_million(0)}.valid()));
  CHECK(usual.valid());
  CHECK(vtr::testing::panics(
      [] { servo::clock_steering steer({.time_constant = s(0), .at_most = per_million(1)}); }));
  CHECK(vtr::testing::panics(
      [] { servo::clock_steering steer({.time_constant = s(1), .at_most = per_million(-1)}); }));
  CHECK(vtr::testing::panics([] {
    servo::clock_steering steer(usual);
    steer.set_time_constant(s(-1));
  }));

  using plain = servo::controller_config;
  const plain good{.time_constant = s(30), .effect = -0.2, .least = 0, .most = 1};
  CHECK(good.valid());
  for (int what = 0; what < 5; ++what) {
    auto bad = good;
    if (what == 0)
      bad.effect = 0.0;
    if (what == 1)
      bad.effect = no_number;
    if (what == 2)
      bad.most = 0.0;
    if (what == 3)
      bad.least = no_number;
    if (what == 4)
      bad.most = HUGE_VAL;
    CHECK(!bad.valid());
  }
}

// The tank of the guide: it leaks 0.05 litres a second, and a valve that is open by 1 lets
// in 0.2.
TEST_CASE("servo controller: the effect is made up for, whatever its size or direction") {
  for (const double effect : {0.2, 0.02, 5.0, -0.2}) {
    const double end = std::fabs(2 / effect);
    servo::controller loop({.time_constant = s(30), .effect = effect, .least = -end, .most = end});
    double is = 0, past = 0;
    for (int second = 0; second < 900; ++second) {
      is += loop.update({.wanted = 10, .is = is}, s(1)) * effect - 0.05;
      past = std::fmax(past, is - 10);
    }
    CHECK(std::fabs(is - 10) < 1e-6);
    CHECK(past < 2.5);
    CHECK(std::fabs(loop.output() * effect - 0.05) < 1e-6);
    CHECK(!loop.at_limit());
  }
}

TEST_CASE("servo controller: the output keeps to its ends, before the first update too") {
  servo::controller pump({.time_constant = s(30), .effect = 1, .least = 0.2, .most = 1});
  CHECK_EQ(pump.output(), 0.2);
  CHECK_EQ(pump.update({.wanted = 0, .is = 100}, s(1)), 0.2);
  CHECK_EQ(pump.update({.wanted = 100, .is = 0}, s(1)), 1.0);
  pump.start_from(7);
  CHECK_EQ(pump.output(), 1.0);
}

TEST_CASE("servo knob: learns a tuning curve, and code_for gives the setting back") {
  servo::knob knob({.lowest = 0, .highest = 65535, .pull = per_million(1)});
  auto truth = [](double code) {
    const double turn = (code - 32767.5) / 32767.5;
    return per_million(0.2 + 1.3 * turn + 0.1 * turn * turn);
  };
  for (int round = 0; round < 40; ++round)
    for (const int code : {1000, 8000, 20'000, 32'000, 44'000, 56'000, 65'000})
      knob.learn(code, fast(truth(code)));
  for (const double ppm : {-0.8, -0.1, 0.0, 0.5, 1.4}) {
    const auto wanted = fast(per_million(ppm));
    CHECK(knob.reaches(wanted));
    CHECK(std::fabs(truth(double(knob.code_for(wanted))).per_million() - ppm) < 1e-3);
    CHECK(std::fabs(knob.rate_at(knob.setting_for(wanted)).fast().per_million() - ppm) < 1e-9);
    CHECK(std::fabs(double(knob.code_for(wanted)) - knob.setting_for(wanted)) <= 0.5);
  }
  CHECK(!knob.reaches(fast(per_million(2))));
  CHECK_EQ(knob.code_for(fast(per_million(2))), 65535);
  CHECK(!knob.reaches(slow(per_million(2))));
  CHECK_EQ(knob.code_for(slow(per_million(2))), 0);
  CHECK(!knob.reaches(fast(per_million(no_number))));
}

// efc_model, which believes nothing, takes half of a level for a wrong pull.
TEST_CASE("servo knob: one measurement moves the level and hardly the pull") {
  servo::knob knob({.lowest = 0, .highest = 65535, .pull = per_million(1)});
  knob.learn(50'000, fast(per_million(0.526 + 0.2))); // 0.2 ppm more than the data sheet
  const auto pull = knob.rate_at(65535) - knob.rate_at(32767.5);
  CHECK(std::fabs(pull.fast().per_million() - 1) < 0.03);
  CHECK(std::fabs(knob.rate_at(50'000).fast().per_million() - 0.726) < 0.001);
}

TEST_CASE("servo knob: a month at one setting leaves the pull alone, and follows the aging") {
  servo::knob knob({.lowest = 0,
                    .highest = 65535,
                    .pull = per_million(-1), // a higher setting is slower
                    .noise = per_million(0.01)});
  clocksim::normal_source noise(3);
  auto truth = [](double code, double days) {
    return per_billion(200 - 1300 * (code - 32767.5) / 32767.5 + 0.3 * days);
  };
  auto measured = [&](double code, double days) {
    return fast(per_billion(truth(code, days).per_billion() + 10 * noise.normal()));
  };
  for (const int code : {8000, 20'000, 32'000, 44'000, 56'000})
    knob.learn(code, measured(code, 0));
  for (int minute = 0; minute < 30 * 1440; ++minute)
    knob.learn(45'000, measured(45'000, minute / 1440.0));
  // 9 ppb of aging; ten thousand minutes behind it are 2.
  const double now = knob.rate_at(45'000).fast().per_billion();
  CHECK(std::fabs(now - truth(45'000, 30).per_billion()) < 3);
  const auto pull = knob.rate_at(65535) - knob.rate_at(32767.5);
  CHECK(std::fabs(pull.slow().per_million() / 1.3 - 1) < 0.05);
}

TEST_CASE("servo knob: what it cannot use is counted, and a knob of nothing stops the program") {
  servo::knob knob({.lowest = 0, .highest = 100, .pull = per_million(1)});
  const auto before = knob.rate_at(70);
  knob.learn(no_number, fast(per_million(1)));
  knob.learn(50, fast(per_million(no_number)));
  knob.learn(-1, fast(per_million(1)));
  knob.learn(101, fast(per_million(1)));
  CHECK_EQ(knob.refused(), 4u);
  CHECK_EQ(knob.rate_at(70), before);

  using config = servo::knob_config;
  CHECK(!(config{.lowest = 5, .highest = 5, .pull = per_million(1)}.valid()));
  CHECK(!(config{.lowest = 0, .highest = 5, .pull = per_million(0)}.valid()));
  CHECK(!(
      config{.lowest = 0, .highest = 5, .pull = per_million(1), .noise = per_million(-1)}.valid()));
  CHECK(vtr::testing::panics(
      [] { servo::knob none({.lowest = 5, .highest = 5, .pull = per_million(1)}); }));
}

TEST_CASE("servo between_steps: the average is what was asked for, up to the ends") {
  for (const double wanted : {3.1, 0.0, 0.004, 254.7, 255.0, -0.0}) {
    servo::between_steps led(0, 255);
    double sum = 0;
    for (int i = 1; i <= 1000; ++i) {
      const auto step = led.next(wanted);
      CHECK(std::fabs(double(step) - wanted) < 1);
      sum += double(step);
      CHECK(std::fabs(sum - i * wanted) <= 0.5001);
    }
  }
  servo::between_steps signed_steps(-8, 7);
  double sum = 0;
  for (int i = 0; i < 1000; ++i)
    sum += double(signed_steps.next(-2.25));
  CHECK_EQ(sum, -2250.0);
}

TEST_CASE("servo between_steps: beyond the ends it is the end, and no number is the last") {
  servo::between_steps led(2, 255);
  CHECK_EQ(led.next(no_number), 2);
  CHECK_EQ(led.next(1e30), 255);
  CHECK_EQ(led.next(no_number), 255);
  CHECK_EQ(led.next(-HUGE_VAL), 2);
  servo::between_steps wide(-(std::int64_t{1} << 32), std::int64_t{1} << 32);
  CHECK_EQ(wide.next(4294967296.0), std::int64_t{1} << 32);
  CHECK(vtr::testing::panics([] { servo::between_steps wrong(2, 1); }));
  CHECK(vtr::testing::panics([] { servo::between_steps wrong(0, (std::int64_t{1} << 32) + 1); }));
}
