#include <array>
#include <cmath>
#include <limits>
#include <vtr/audio_dynamics/band.hpp>
#include <vtr/testing/testing.hpp>
using namespace vtr::audio_dynamics;

TEST_CASE("dynamics control: independent long double envelopes sustain and relief") {
  for (double rate : {10000., 11111.25, 48000., 192000.}) {
    controller_config c;
    c.amount = .8;
    c.punch_preserve = .6;
    c.curve = {-30, 3, 6, 6};
    auto p = control_plan::prepare(rate, c);
    REQUIRE(p);
    group_state actual{};
    long double fast = 0, body = 0, sustain = 0, relief = 0;
    const auto alpha = [&](double seconds) {
      return std::exp(-1.L / (static_cast<long double>(rate) * seconds));
    };
    const auto af = alpha(c.fast_seconds), ab = alpha(c.body_seconds), ae = alpha(c.engage_seconds),
               ar = alpha(c.recover_seconds), up = alpha(c.relief_rise_seconds),
               down = alpha(c.relief_fall_seconds);
    for (unsigned n = 0; n < 4096; ++n) {
      const double power = n < 128 ? 0. : ((n % 1000) < 70 ? .5 : .004);
      auto next = controller::evaluate(*p, actual, power, {c.amount, c.punch_preserve});
      REQUIRE(next);
      actual = *next;
      fast = af * fast + (1 - af) * power;
      body = ab * body + (1 - ab) * power;
      long double target = 0, onset = 0;
      if (body >= 1e-12L) {
        const auto db = 10 * std::log10(body), delta = db + 30;
        onset = std::clamp((10 * std::log10(std::max(fast, 1e-12L)) - db - 3) / 6, 0.L, 1.L);
        const auto knee = delta <= -3  ? 0.L
                          : delta >= 3 ? (1 - 1 / 3.L) * delta
                                       : (1 - 1 / 3.L) * (delta + 3) * (delta + 3) / 12;
        target = -std::min(6.L, knee);
      }
      const auto a = target < sustain ? ae : ar;
      sustain = a * sustain + (1 - a) * target;
      const auto wanted = -sustain * static_cast<long double>(c.punch_preserve) * onset;
      const auto r = wanted > relief ? up : down;
      relief = std::clamp(r * relief + (1 - r) * wanted, 0.L, -sustain);
      const auto gain = static_cast<long double>(c.amount) * (sustain + relief);
      CHECK(std::abs(actual.fast.value - fast) < 2e-13L);
      CHECK(std::abs(actual.body.value - body) < 2e-13L);
      CHECK(std::abs(actual.sustain_db - sustain) < 2e-10L);
      CHECK(std::abs(actual.relief_db - relief) < 2e-10L);
      CHECK(std::abs(actual.gain_db - gain) < 2e-10L);
      CHECK(actual.gain_db <= 0 && actual.gain_db >= -6);
    }
  }
}
TEST_CASE(
    "dynamics control: repeated attacks use relief timing independently of sustain recovery") {
  controller_config c;
  c.amount = 1;
  c.punch_preserve = 1;
  c.curve = {-40, 10, 0, 6};
  c.fast_seconds = .005;
  c.onset_db = .5;
  c.onset_width_db = 1;
  auto quick = control_plan::prepare(10000, c);
  c.relief_rise_seconds = .2;
  auto slow = control_plan::prepare(10000, c);
  REQUIRE(quick && slow);
  group_state a{}, b{};
  auto step = [&](double power) {
    auto x = controller::evaluate(*quick, a, power, {1, 1}),
         y = controller::evaluate(*slow, b, power, {1, 1});
    REQUIRE(x && y);
    a = *x;
    b = *y;
    CHECK(a.sustain_db == b.sustain_db);
  };
  for (unsigned n = 0; n < 20000; ++n)
    step(.01);
  for (unsigned burst = 0; burst < 3; ++burst) {
    for (unsigned n = 0; n < 60; ++n)
      step(1);
    CHECK(a.gain_db > b.gain_db + .5);
    for (unsigned n = 0; n < 4000; ++n)
      step(.01);
  }
  for (unsigned n = 0; n < 20000; ++n)
    step(.01);
  CHECK(std::abs(a.gain_db - b.gain_db) < .01);
}
TEST_CASE("dynamics control: finite ramps retarget without resetting histories and finish at exact "
          "endpoints") {
  auto p = control_plan::prepare(11111.25);
  REQUIRE(p);
  CHECK(p->ramp_frames() == 112);
  control_ramp ramp;
  REQUIRE(ramp.reset({.2, .3}));
  REQUIRE(ramp.retarget({.8, .9}, 112));
  for (unsigned n = 0; n < 56; ++n)
    ramp.advance();
  CHECK(std::abs(ramp.current().amount - .5) < 1e-14);
  const auto before = ramp.current();
  CHECK(!ramp.reset({std::numeric_limits<double>::quiet_NaN(), .5}));
  CHECK(ramp.current() == before && ramp.remaining() == 56);
  REQUIRE(ramp.retarget({.8, .9}, 112));
  CHECK(ramp.remaining() == 56);
  CHECK(!ramp.retarget({2, .5}, 112));
  CHECK(ramp.current() == before && ramp.target() == controls{.8, .9});
  REQUIRE(ramp.retarget({0, 0}, 112));
  CHECK(ramp.current() == before && ramp.remaining() == 112);
  for (unsigned n = 0; n < 111; ++n)
    ramp.advance();
  CHECK(ramp.current().amount > 0);
  ramp.advance();
  CHECK(ramp.current() == controls{0, 0} && ramp.remaining() == 0);
  ramp.advance();
  CHECK(ramp.current() == controls{0, 0});
  CHECK(!ramp.retarget({1, 1}, 0));
}
TEST_CASE("dynamics control: punch only ramps finish at zero amount while wet state freezes") {
  config c;
  c.bypass = bypass_mode::freeze;
  auto p = prepare(10000, c);
  REQUIRE(p);
  std::array<vtr::signal_filter::section_state, 1> band{};
  std::array<group_state, 1> states{};
  std::array<group_geometry, 1> links{};
  std::array<double, 1> bands{}, energy{}, frame{.25};
  processor node;
  REQUIRE(node.bind(*p, {1}, {band, states, links, bands, energy}));
  REQUIRE(node.set_controls({0, .1}));
  band[0].z1 = std::numeric_limits<double>::max();
  const auto before = band;
  for (unsigned n = 0; n < 100; ++n)
    REQUIRE(node.process(frame));
  CHECK(frame[0] == .25 && band == before && states[0].body.value == 0);
  CHECK(node.current_controls() == controls{0, .1} && node.ramp_remaining() == 0);
  REQUIRE(node.set_controls({1, 1}));
  const auto target = node.target_controls();
  CHECK(!node.set_controls({-1, .5}));
  CHECK(node.target_controls() == target);
  node.reset();
  CHECK(node.current_controls() == controls{c.amount, c.punch_preserve});
  CHECK(node.target_controls() == node.current_controls() && node.ramp_remaining() == 0);
  REQUIRE(node.set_controls({1, 1}));
  frame[0] = std::numeric_limits<double>::infinity();
  CHECK(!node.process(frame) && node.ramp_remaining() == 100);
}
TEST_CASE("dynamics control: new timing boundaries and invalid states are rejected") {
  const auto nan = std::numeric_limits<double>::quiet_NaN();
  for (unsigned i = 0; i < 3; ++i) {
    controller_config c;
    if (i == 0)
      c.relief_rise_seconds = 0;
    if (i == 1)
      c.relief_fall_seconds = nan;
    if (i == 2)
      c.control_seconds = 1e10;
    CHECK(!control_plan::prepare(48000, c));
  }
  auto p = control_plan::prepare(48000);
  REQUIRE(p);
  group_state s;
  s.relief_db = -1;
  CHECK(!controller::evaluate(*p, s, .1, {1, 1}));
  s = {};
  s.fast.value = nan;
  CHECK(!controller::evaluate(*p, s, .1, {1, 1}));
  CHECK(!controller::evaluate(*p, {}, -.1, {1, 1}));
  CHECK(!controller::evaluate(*p, {}, .1, {nan, 1}));
}
TEST_CASE("dynamics control: relief never exceeds the recovering sustained cut") {
  auto p = control_plan::prepare(48000);
  REQUIRE(p);
  group_state state;
  state.sustain_db = -.01;
  state.relief_db = 6;
  state.gain_db = 0;
  auto next = controller::evaluate(*p, state, 0, {1, 1});
  REQUIRE(next);
  CHECK(next->relief_db <= -next->sustain_db);
  CHECK(next->gain_db == 0);
}
