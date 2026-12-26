// The enhancer in a chain, measured on sound. Its curves are `contour_test`'s; what it should
// sound like is no test's to say.
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstring>
#include <limits>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/audio/chain.hpp>
#include <vtr/audio_sample/sound.hpp>
#include <vtr/contour/enhancer.hpp>
#include <vtr/filter_design/named.hpp>
#include <vtr/filter_design/response.hpp>
#include <vtr/testing/testing.hpp>

namespace audio = vtr::audio;
namespace contour = vtr::contour;

namespace {
using section = vtr::signal_filter::section_coefficients;

std::vector<float> tone(double rate, double hz, double height, double seconds) {
  std::vector<float> made(static_cast<std::size_t>(rate * seconds));
  for (std::size_t i = 0; i < made.size(); ++i)
    made[i] = static_cast<float>(height *
                                 std::sin(6.283185307179586 * hz * static_cast<double>(i) / rate));
  return made;
}
// The level of a tone in the last second of a sound, 0 dB being full scale.
double level_db(std::span<const float> sound, double rate, double hz) {
  const auto end = sound.last(static_cast<std::size_t>(rate));
  double along = 0, across = 0;
  for (std::size_t i = 0; i < end.size(); ++i) {
    const double at = 6.283185307179586 * hz * static_cast<double>(i) / rate;
    along += static_cast<double>(end[i]) * std::sin(at);
    across += static_cast<double>(end[i]) * std::cos(at);
  }
  return 20 * std::log10(2 * std::hypot(along, across) / static_cast<double>(end.size()));
}
double change_db(double rate, double hz, contour::enhancer how) {
  auto sound = tone(rate, hz, 0.05, 2);
  const double before = level_db(sound, rate, hz);
  audio::chain runs{audio::mono(rate), how};
  runs.process(sound);
  return level_db(sound, rate, hz) - before;
}
double highest(std::span<const float> sound) {
  double most = 0;
  for (const float sample : sound)
    most = std::max(most, std::fabs(static_cast<double>(sample)));
  return most;
}
bool near(double one, double two, double by) { return std::fabs(one - two) < by; }
double db(std::span<const section> made, double rate, double hz) {
  return vtr::filter_design::response_db(made, rate, hz);
}
} // namespace

TEST_CASE("enhancer: the three named settings are the measured steps 8, 16 and 32") {
  static_assert(contour::enhancer{} == contour::yellow && contour::yellow.bass == 0.6);
  static_assert(contour::orange.bass == 0.8 && contour::red.bass == 1);
  for (const double rate : {10000.0, 44100.0, 192000.0}) {
    CHECK(near(change_db(rate, 60, contour::yellow), 8.2, 0.1));
    CHECK(near(change_db(rate, 60, contour::orange), 10.7, 0.1));
    CHECK(near(change_db(rate, 23, contour::red), 14.9, 0.1));
    for (const auto& how : {contour::yellow, contour::orange, contour::red})
      CHECK(near(change_db(rate, 1000, how), 0, 0.01));
  }
}
TEST_CASE("enhancer: it is the three filters of prepare, and nothing else") {
  auto sound = tone(48000, 220, 0.2, 0.5);
  const auto dry = sound;
  audio::chain runs{audio::mono(48000), contour::enhancer{.bass = 0.9, .treble = 0.4}};
  runs.process(sound);
  const auto made = contour::prepare(48000, {.bass = 0.9, .treble = 0.4});
  REQUIRE(made);
  std::array<vtr::signal_filter::section_state, 3> kept{};
  double worst = 0;
  for (std::size_t i = 0; i < dry.size(); ++i) {
    double sample = static_cast<double>(dry[i]);
    for (std::size_t j = 0; j < kept.size(); ++j) {
      const auto done = vtr::signal_filter::evaluate((*made)[j], kept[j], sample);
      kept[j] = done.next;
      sample = done.output;
    }
    worst = std::max(worst, std::fabs(sample - static_cast<double>(sound[i])));
  }
  CHECK(worst < 1e-7);
}
TEST_CASE("enhancer: with both knobs at 0 the sound comes out bit for bit") {
  auto sound = tone(44100, 50, 0.7, 0.5);
  const auto before = sound;
  audio::chain runs{audio::mono(44100), contour::enhancer{.bass = 0}};
  runs.process(sound);
  CHECK(std::memcmp(sound.data(), before.data(), sound.size() * sizeof(float)) == 0);
}
TEST_CASE("enhancer: room is the top of the curve, and turned down by it no tone goes over") {
  CHECK_EQ(contour::room({.bass = 0}).value, 0.0);
  CHECK(near(contour::room(contour::yellow).value, 8.6, 0.05));
  CHECK(near(contour::room(contour::orange).value, 12.0, 0.05));
  CHECK(near(contour::room(contour::red).value, 14.9, 0.05));
  CHECK_EQ(contour::room({.bass = 7}).value, contour::room(contour::red).value);
  const double nan = std::numeric_limits<double>::quiet_NaN();
  CHECK_EQ(contour::room({.bass = nan, .treble = 1}).value, 0.0);
  CHECK_EQ(contour::room({.treble = nan}).value, 0.0);
  for (const double rate : {10000.0, 44100.0, 192000.0})
    for (const double bass : {0.0, 0.1, 0.5, 1.0})
      for (const double treble : {0.0, 0.5, 1.0}) {
        const contour::enhancer how{bass, treble};
        const auto made = contour::prepare(rate, {bass, treble});
        REQUIRE(made);
        double top = 0;
        for (double hz = 5; hz < rate / 2; hz *= 1.01)
          top = std::max(top, db(*made, rate, hz));
        const double room = contour::room(how).value;
        CHECK(near(top, room, 0.05));
      }
  CHECK(near(contour::room({.bass = 0, .treble = 1}).value, 14.9, 0.05));
  auto loud = tone(48000, 23, 1, 3);
  audio::chain with{audio::mono(48000), audio::gain(-contour::room(contour::red)), contour::red};
  with.process(loud);
  CHECK(near(highest(std::span<const float>(loud).last(48000)), 1, 0.01));
}
TEST_CASE("enhancer: a treble that is turned while it plays makes no step") {
  constexpr double rate = 48000;
  auto sound = tone(rate, 60, 0.2, 4);
  audio::chain runs{audio::mono(rate), contour::enhancer{.bass = 0}};
  std::size_t at = 0;
  // A deep tone does not hear the treble, but it would hear a click.
  for (const double treble : {0.0, 1e-3, 0.5, 1.0, 0.0, 1.0, 0.0, 0.0}) {
    CHECK(runs.set(contour::enhancer{.bass = 0, .treble = treble}));
    runs.process(std::span(sound).subspan(at, 24000));
    at += 24000;
  }
  double most = 0;
  for (std::size_t i = 1; i < at; ++i)
    most = std::max(most, std::fabs(static_cast<double>(sound[i]) - sound[i - 1]));
  CHECK(most < 1.02 * 0.2 * 6.283185307179586 * 60 / rate);
  // And a high one ends where the knob says.
  for (const double hz : {10000.0, 17000.0})
    CHECK(near(change_db(rate, hz, {.bass = 0, .treble = 1}),
               db(*contour::prepare(rate, {0, 1}), rate, hz), 0.01));
}
TEST_CASE("enhancer: a knob turns while it plays without a step, through 0 and 0.2 too") {
  constexpr double rate = 48000;
  auto sound = tone(rate, 60, 0.2, 16);
  const std::span<float> all(sound);
  // Bass that was let in, and bass alone: a click would show as a jump from sample to sample.
  const double own = 0.2 * 6.283185307179586 * 60 / rate;
  audio::chain runs{audio::mono(rate), contour::enhancer{.bass = 0}};
  const contour::enhancer wishes[]{{0.1},      {0.199}, {0.2}, {0.201}, contour::red,
                                   {0.8, 1.0}, {0.05},  {0},   {1, 1},  {0}};
  runs.process(all.first(24000));
  std::size_t at = 24000;
  for (const auto& how : wishes) {
    CHECK(runs.set(how));
    CHECK(runs.set(how));
    runs.process(all.subspan(at, 72000));
    at += 72000;
    CHECK(near(level_db(all.first(at), rate, 60) - 20 * std::log10(0.2),
               db(*contour::prepare(rate, {how.bass, how.treble}), rate, 60), 0.05));
  }
  double most = 0;
  for (std::size_t i = 1; i < at; ++i)
    most = std::max(most, std::fabs(static_cast<double>(sound[i]) - sound[i - 1]));
  // At its loudest, 12.1 dB up, the tone itself goes by this much.
  CHECK(most < 1.02 * own * std::pow(10, 12.1 / 20));
  // Back at 0 it is the plain sound again.
  const auto plain = tone(rate, 60, 0.2, 16);
  double off = 0;
  for (std::size_t i = at - 4800; i < at; ++i)
    off = std::max(off, std::fabs(static_cast<double>(sound[i]) - plain[i]));
  CHECK(off < 1e-7);
}
TEST_CASE("enhancer: a knob turned while it plays is right at every rate") {
  for (const double rate : {10000.0, 44100.0, 192000.0}) {
    auto sound = tone(rate, 23, 0.05, 3);
    const double before = level_db(sound, rate, 23);
    audio::chain runs{audio::mono(rate), contour::enhancer{.bass = 0}};
    runs.process(std::span(sound).first(sound.size() / 10));
    REQUIRE(runs.set(contour::red));
    runs.process(std::span(sound).subspan(sound.size() / 10));
    CHECK(near(level_db(sound, rate, 23) - before, 14.9, 0.05));
  }
}
TEST_CASE("enhancer: half the strength of red is not orange, as the guide says") {
  constexpr double rate = 48000;
  const auto half = [&](double hz) {
    auto sound = tone(rate, hz, 0.05, 3);
    const double before = level_db(sound, rate, hz);
    audio::chain runs{audio::mono(rate), contour::red};
    runs.set_strength(0.5);
    runs.process(sound);
    return level_db(sound, rate, hz) - before;
  };
  const auto orange = [&](double hz) { return change_db(rate, hz, contour::orange); };
  // It is softer than orange at the top of the hill and stands deeper.
  CHECK(half(60) < orange(60) - 2);
  CHECK(half(23) > half(40) + 0.3 && orange(23) < orange(35));
}
TEST_CASE("enhancer: beside an ordinary boost it is what the guide says") {
  constexpr double rate = 48000;
  // How much later than the voices a pitch comes out, in milliseconds: the slope of the phase.
  const auto late = [](std::span<const section> made, double hz) {
    const auto delay = [&](double at) {
      const auto turn = [&](double pitch) {
        const std::complex<double> z = std::polar(1.0, -2 * vtr::fmath::pi * pitch / rate);
        std::complex<double> all = 1;
        for (const section& one : made)
          all *= (one.b0 + one.b1 * z + one.b2 * z * z) / (1.0 + one.a1 * z + one.a2 * z * z);
        return all;
      };
      const double step = at * 1e-4;
      return -std::arg(turn(at + step) / turn(at - step)) / (4 * vtr::fmath::pi * step) * 1000;
    };
    return delay(hz) - delay(1000);
  };
  const auto orange = contour::prepare(rate, {.bass = 0.8}), red = contour::prepare(rate, {1});
  REQUIRE(orange && red);
  const double same = db(*orange, rate, 60);
  const section boost = *vtr::filter_design::peaking(rate, {.hz = 60, .q = 0.7, .db = same});
  const auto more = [&](double hz) { return db(*orange, rate, hz) - db({&boost, 1}, rate, hz); };
  CHECK(near(same, 10.7, 0.05));
  CHECK(near(more(20), 9.0, 0.06));
  CHECK(near(more(30), 6.9, 0.06));
  CHECK(near(more(120), 2.2, 0.06));
  CHECK(near(more(200), 2.2, 0.06));
  CHECK(near(late(*red, 30), 4.6, 0.06));
  CHECK(near(late(*red, 60), 1.4, 0.06));
}
TEST_CASE("enhancer: the phase of red is what the README says") {
  constexpr double rate = 48000;
  const auto red = contour::prepare(rate, {1});
  REQUIRE(red);
  // How much later than it went in a steady tone comes out, in milliseconds.
  const auto later = [&](double hz) {
    const std::complex<double> z = std::polar(1.0, -2 * vtr::fmath::pi * hz / rate);
    std::complex<double> all = 1;
    for (const section& one : *red)
      all *= (one.b0 + one.b1 * z + one.b2 * z * z) / (1.0 + one.a1 * z + one.a2 * z * z);
    return -std::arg(all) / (2 * vtr::fmath::pi * hz) * 1000;
  };
  CHECK(near(later(20), -2.6, 0.06));
  CHECK(near(later(40), 1.1, 0.06));
  CHECK(near(later(60), 1.4, 0.06));
  CHECK(near(later(100), 1.15, 0.06));
}
TEST_CASE("enhancer: a rate without filters and a knob that is no number are refused by name") {
  const double nan = std::numeric_limits<double>::quiet_NaN();
  for (const double rate : {8000.0, 9999.0, 192001.0})
    CHECK(!audio::chain_for(vtr::audio_sample::sound(audio::mono(rate), 0.1), contour::enhancer{}));
  const auto made =
      audio::chain_for(vtr::audio_sample::sound(audio::mono(8000), 0.1), contour::enhancer{});
  REQUIRE(!made);
  CHECK(made.error().why == audio::error::rate);
  CHECK_EQ(std::string_view(describe(made.error())),
           "the contour enhancer needs 10000 to 192000 samples a second, and this sound has "
           "8000");
  audio::chain runs{audio::stereo(48000), contour::enhancer{}};
  const auto refused = runs.set(contour::enhancer{.bass = nan});
  CHECK(!refused);
  CHECK(!runs.set(contour::enhancer{.treble = nan}));
  CHECK(runs.set(contour::enhancer{.bass = 1000}));
}
