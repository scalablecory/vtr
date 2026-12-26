// The three filters of `prepare`: against the curves that were measured on a ZO2 2.3, against a
// reference of 100 digits made from the circuit's impedances, and over both knobs and all rates.
#include "contour_reference.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <span>
#include <vtr/contour/model.hpp>
#include <vtr/filter_design/response.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>
using namespace vtr::contour;

namespace {
using section = vtr::signal_filter::section_coefficients;
constexpr double rates[]{10000, 11111.25, 16000, 44100, 48000, 96000, 192000};

struct point {
  double step, hz, db;
};
constexpr point measured[]{
#include "zo2_measured.inc"
};

double db(const std::array<section, 3>& made, double rate, double hz) {
  return vtr::filter_design::response_db(std::span<const section>(made), rate, hz);
}
// What the unit gave a pitch against its own 1000 Hz: straight lines between the points.
double unit_middle(double step) {
  const point* under = nullptr;
  for (const point& at : measured) {
    if (at.step != step)
      continue;
    if (at.hz >= 1000 && under)
      return under->db +
             (at.db - under->db) * std::log(1000 / under->hz) / std::log(at.hz / under->hz);
    under = &at;
  }
  return std::numeric_limits<double>::quiet_NaN();
}
double knob_of(double step) { return std::log2(step) / 5; }
} // namespace

TEST_CASE("contour: each error has a text of its own") {
  CHECK_EQ(vtr::testing::error_text_fault(error::invalid_rate, error::unrepresentable), "");
}
TEST_CASE("contour: the measured curves, from 15 Hz to 20 kHz") {
  std::size_t used = 0;
  for (const double rate : {44100.0, 48000.0, 96000.0, 192000.0}) {
    double worst = 0;
    for (const double step : {2.0, 4.0, 8.0, 16.0, 32.0}) {
      const auto made = prepare(rate, {.bass = knob_of(step)});
      REQUIRE(made);
      const double middle = unit_middle(step);
      for (const point& at : measured)
        if (at.step == step) {
          worst = std::max(worst, std::fabs(db(*made, rate, at.hz) - (at.db - middle)));
          ++used;
        }
    }
    std::printf("at %.0f Hz a rate, %.2f dB from the unit at most\n", rate, worst);
    CHECK(worst < 0.18);
  }
  CHECK(used > 4 * 300);
}
TEST_CASE("contour: samples as the reference of 100 digits has them, at every rate") {
  double worst = 0;
  for (const auto& run : contour_reference::runs) {
    const auto made = prepare(run.rate, {run.bass, run.treble});
    REQUIRE(made);
    std::array<vtr::signal_filter::section_state, 3> kept{};
    const int all = contour_reference::frames, part = static_cast<int>(run.first.size());
    for (int i = 0; i < all; ++i) {
      double sample = i == 0 ? 1 : ((i * 73 + 19) % 257 - 128) / 256.0;
      for (std::size_t j = 0; j < kept.size(); ++j) {
        const auto done = vtr::signal_filter::evaluate((*made)[j], kept[j], sample);
        kept[j] = done.next;
        sample = done.output;
      }
      if (i < part)
        worst = std::max(worst, std::fabs(sample - run.first[static_cast<std::size_t>(i)]));
      if (i >= all - part)
        worst =
            std::max(worst, std::fabs(sample - run.last[static_cast<std::size_t>(i - all + part)]));
    }
  }
  std::printf("%.1e from the reference at most\n", worst);
  CHECK(worst < 1e-10);
}
TEST_CASE("contour: every place of both knobs has stable filters, 1000 Hz as loud as it was") {
  for (const double rate : rates)
    for (int bass = 0; bass <= 400; ++bass)
      for (const double treble : {0.0, 1e-300, 0.001, 0.3, 1.0}) {
        const auto made = prepare(rate, {bass / 400.0, treble});
        REQUIRE(made);
        for (const section& one : *made)
          REQUIRE(vtr::signal_filter::validate(one));
        REQUIRE(std::fabs(db(*made, rate, 1000)) < 1e-9);
      }
  // Where the plain sound is about to be gone, and where the circuit has just come in.
  for (const double bass : {1e-300, 1e-9, 0.2 * (1 - 1e-3), 0.2 * (1 - 1e-4), 0.2 * (1 - 1e-15)})
    CHECK(prepare(48000, {.bass = bass}));
}
TEST_CASE("contour: a knob beyond its end stands there, and what is no number is refused") {
  constexpr double inf = std::numeric_limits<double>::infinity();
  constexpr double nan = std::numeric_limits<double>::quiet_NaN();
  for (const double far : {1.001, 40.0, inf}) {
    CHECK(*prepare(48000, {far, far}) == *prepare(48000, {1, 1}));
    CHECK(*prepare(48000, {-far, -far}) == *prepare(48000, {0, 0}));
  }
  for (const double rate : {9999.0, 192001.0, inf, nan}) {
    const auto made = prepare(rate);
    CHECK(!made && made.error() == error::invalid_rate);
  }
  for (const controls knobs : {controls{nan, 0}, controls{0.5, nan}}) {
    const auto made = prepare(48000, knobs);
    CHECK(!made && made.error() == error::invalid_control);
  }
}
TEST_CASE("contour: at 0 a knob changes nothing at all") {
  for (const double rate : rates) {
    CHECK(*prepare(rate, {0, 0}) == std::array<section, 3>{});
    // And a hair above 0 it is no step.
    for (double hz = 5; hz < rate / 2; hz *= 1.3) {
      CHECK(std::fabs(db(*prepare(rate, {1e-5, 0}), rate, hz)) < 1e-3);
      CHECK(std::fabs(db(*prepare(rate, {0, 1e-5}), rate, hz)) < 1e-3);
    }
  }
}
TEST_CASE("contour: a knob that turns up gives more, evenly, and never a notch") {
  constexpr double rate = 48000;
  double top_before = 0, at_before = 1e9;
  std::array<double, 120> most{};
  for (int turn = 1; turn <= 200; ++turn) {
    const auto made = prepare(rate, {.bass = turn / 200.0});
    double top = 0, at = 0, hz = 5, last = -1e9, sinks = 0;
    for (std::size_t i = 0; i < most.size(); ++i, hz *= 1.05) {
      const double level = db(*made, rate, hz);
      if (level > top) {
        top = level;
        at = hz;
      }
      // From 30 Hz to the voices nothing gets softer again; 20 Hz by a third of a decibel.
      if (hz >= 20 && hz < 1000)
        CHECK(level > most[i] - (hz < 30 ? 0.35 : 0.001));
      most[i] = std::max(most[i], level);
      // One hill: what sinks does not rise again below the voices.
      sinks += level < last - 1e-6 ? 1 : 0;
      if (hz < 900 && sinks > 0)
        CHECK(level < last + 1e-6);
      last = level;
    }
    CHECK(top > top_before && top < top_before + 0.1); // 15 dB in 200 parts
    if (turn >= 40)
      CHECK(at <= at_before);
    top_before = top;
    at_before = at;
  }
}
TEST_CASE("contour: the treble gets as high as the bass, at every rate") {
  const auto top_of = [](double rate, controls knobs, double from, double to) {
    const auto made = prepare(rate, knobs);
    point top{0, 0, 0};
    for (double hz = from; hz < to; hz *= 1.002)
      if (const double level = db(*made, rate, hz); level > top.db)
        top = {0, hz, level};
    return top;
  };
  const double bass = top_of(48000, {.bass = 1}, 10, 100).db;
  for (const double rate : rates) {
    const point top = top_of(rate, {0, 1}, 1100, rate / 2);
    CHECK(std::fabs(top.db - bass) < 0.05);
    CHECK(std::fabs(top.hz / std::min(17000.0, 0.4 * rate) - 1) < 0.005);
    // Equal turns give equal steps of the top, from the very first on, and it goes up in pitch.
    point before{0, 0, 0};
    for (int turn = 1; turn <= 50; ++turn) {
      const point now = top_of(rate, {0, turn / 50.0}, 1100, rate / 2);
      CHECK(std::fabs(now.db - before.db - bass / 50) < 0.01);
      CHECK(now.hz >= before.hz);
      if (turn >= 10) // below that the hill is flat, and its top sits a little beside its place
        CHECK(std::fabs(now.hz / std::min(7000 * std::pow(17 / 7.0, turn / 50.0), 0.4 * rate) - 1) <
              0.02);
      before = now;
    }
  }
  // What a listener gets of it, against 1000 Hz, as the README says.
  constexpr point heard[]{{0, 5000, 3.1}, {0, 8000, 6.2}, {0, 10000, 8.4}, {0, 12000, 10.5}};
  for (const point& at : heard) {
    CHECK(std::fabs(db(*prepare(44100, {0, 1}), 44100, at.hz) - at.db) < 0.1);
    CHECK(std::fabs(db(*prepare(192000, {0, 1}), 192000, at.hz) - at.db) < 1);
  }
}
TEST_CASE("contour: a treble knob that turns up gives more at each pitch") {
  for (const double rate : {44100.0, 48000.0, 96000.0, 192000.0})
    for (double hz = 1100; hz < 20000; hz *= 1.05) {
      double before = 0;
      for (int turn = 1; turn <= 50; ++turn) {
        const double now = db(*prepare(rate, {0, turn / 50.0}), rate, hz);
        CHECK(now > before - 0.01);
        before = now;
      }
    }
}
TEST_CASE("contour: the treble leaves the bass on its curve") {
  double worst = 0;
  for (const double rate : rates)
    for (const double bass : {0.05, 0.2, 0.4, 0.6, 0.8, 1.0}) {
      const auto alone = prepare(rate, {bass, 0});
      for (const double treble : {0.001, 0.25, 0.5, 0.75, 1.0}) {
        const auto both = prepare(rate, {bass, treble});
        for (double hz = 5; hz < 640; hz *= 1.2)
          worst = std::max(worst, std::fabs(db(*both, rate, hz) - db(*alone, rate, hz)));
      }
    }
  std::printf("the treble moves the bass by %.2f dB at most\n", worst);
  CHECK(worst < 0.2);
}
TEST_CASE("contour: repeated default preparation and silence are deterministic") {
  auto co = prepare(48000);
  REQUIRE(co);
  CHECK(*co == *prepare(48000));
  std::array<vtr::signal_filter::section_state, 6> state{};
  std::array<double, 2> work{};
  vtr::audio_process::cascade filter;
  REQUIRE(filter.bind(*co, 2, {state, work}));
  std::array<float, 64> silence{}, out{};
  REQUIRE(filter.process(silence, out).produced == 32);
  CHECK(out == silence);
}
TEST_CASE("contour: excited stereo channels match independent mono histories") {
  const auto co = prepare(48000, {1, 0.5});
  REQUIRE(co);
  std::array<vtr::signal_filter::section_state, 6> stereo_state{};
  std::array<vtr::signal_filter::section_state, 3> mono_state{};
  std::array<double, 2> stereo_work{};
  std::array<double, 1> mono_work{};
  vtr::audio_process::cascade stereo, mono;
  REQUIRE(stereo.bind(*co, 2, {stereo_state, stereo_work}));
  REQUIRE(mono.bind(*co, 1, {mono_state, mono_work}));
  for (unsigned i = 0; i < 512; ++i) {
    const float value =
        i == 0 ? 1.f : static_cast<float>(static_cast<int>((i * 73 + 19) % 257) - 128) / 256.f;
    std::array<float, 2> input{value, 0}, output{};
    std::array<float, 1> single{value}, expected{};
    REQUIRE(stereo.process(input, output).produced == 1);
    REQUIRE(mono.process(single, expected).produced == 1);
    CHECK(std::abs(output[0] - expected[0]) < 1e-7f && output[1] == 0);
  }
  for (std::size_t i = 3; i < stereo_state.size(); ++i)
    CHECK(stereo_state[i] == vtr::signal_filter::section_state{});
}
