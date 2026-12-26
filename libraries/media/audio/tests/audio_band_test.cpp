// A band that is held back: how far, what is left alone, and how a setting changes.
#include "signals.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <limits>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/audio/band.hpp>
#include <vtr/audio/chain.hpp>
#include <vtr/audio_dynamics/band.hpp>
#include <vtr/audio_sample/sound.hpp>
#include <vtr/testing/testing.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;

namespace {
constexpr double rate = 48000;

std::vector<float> tone(double hz, double height, std::size_t frames, double phase = 0) {
  std::vector<float> made(frames);
  for (std::size_t i = 0; i < frames; ++i)
    made[i] = static_cast<float>(
        height * std::sin(6.283185307179586 * hz * static_cast<double>(i) / rate + phase));
  return made;
}
// How high a tone of `hz` is in the last `frames` of a sound, whatever else is there.
double height(std::span<const float> sound, double hz, std::size_t frames = 24000) {
  double a = 0, b = 0;
  for (std::size_t i = sound.size() - frames; i < sound.size(); ++i) {
    const double at = 6.283185307179586 * hz * static_cast<double>(i) / rate;
    a += static_cast<double>(sound[i]) * std::sin(at);
    b += static_cast<double>(sound[i]) * std::cos(at);
  }
  return 2 * std::sqrt(a * a + b * b) / static_cast<double>(frames);
}
double db(double factor) { return 20 * std::log10(factor); }
template <class... Effects>
std::vector<float> through(std::vector<float> sound, Effects... effects) {
  audio::chain runs{audio::mono(rate), effects...};
  runs.process(sound);
  return sound;
}
} // namespace

TEST_CASE("hold_back: a loud tone in the band goes down as threshold, ratio and most say") {
  const audio::holding how{.q = 1.5, .threshold = -24_dB, .ratio = 10};
  for (const double in : {-30.0, -14.0, -4.0}) {
    const auto heard =
        through(tone(80, std::pow(10, in / 20), 96000), audio::hold_back(80_Hz, how));
    const double wanted = in < -27 ? in : in - 0.9 * (in + 24);
    CHECK(std::fabs(db(height(heard, 80)) - wanted) < 0.1);
  }
  audio::holding little = how;
  little.most = 3_dB;
  const auto heard = through(tone(80, 0.5, 96000), audio::hold_back(80_Hz, little));
  CHECK(std::fabs(db(height(heard, 80) / 0.5) + 3) < 0.01);
}
TEST_CASE("hold_back: its threshold means what the compressor's does") {
  const auto loud = tone(100, 0.5, 96000);
  const auto band =
      through(loud, audio::hold_back(100_Hz, {.threshold = -20_dB, .ratio = 3, .knee = 6_dB}));
  const auto all = through(loud, audio::compressor{.threshold = -20_dB, .ratio = 3, .knee = 6_dB});
  CHECK(std::fabs(db(height(band, 100) / height(all, 100))) < 0.1);
}
TEST_CASE("hold_back: what is quiet, and what is outside the band, stays as it was") {
  const auto quiet = tone(73, 0.03, 48000);
  const auto heard = through(quiet, audio::hold_back(73_Hz));
  CHECK(std::memcmp(heard.data(), quiet.data(), quiet.size() * sizeof(float)) == 0);

  auto both = tone(73, 0.5, 96000);
  const auto high = tone(2000, 0.1, 96000);
  for (std::size_t i = 0; i < both.size(); ++i)
    both[i] += high[i];
  const auto held = through(both, audio::hold_back(73_Hz, {.q = 1.5, .ratio = 10}));
  CHECK(db(height(held, 73) / 0.5) < -12);
  CHECK(std::fabs(db(height(held, 2000) / 0.1)) < 0.05);
}
TEST_CASE("hold_back: all channels are turned alike") {
  const auto left = tone(80, 0.6, 96000), right = tone(80, 0.06, 96000);
  std::vector<float> sound(2 * left.size());
  for (std::size_t i = 0; i < left.size(); ++i) {
    sound[2 * i] = left[i];
    sound[2 * i + 1] = right[i];
  }
  audio::chain room{audio::stereo(rate), audio::hold_back(80_Hz, {.q = 1.5, .ratio = 10})};
  room.process(sound);
  std::vector<float> one(left.size()), two(left.size());
  for (std::size_t i = 0; i < left.size(); ++i) {
    one[i] = sound[2 * i];
    two[i] = sound[2 * i + 1];
  }
  const double by = db(height(one, 80) / 0.6);
  CHECK(by < -10);
  CHECK(std::fabs(by - db(height(two, 80) / 0.06)) < 0.01);
}
TEST_CASE("hold_back: more punch lets more of a stroke's beginning through") {
  // Silence, then a loud tone: the tenth of a second after it begins.
  std::vector<float> stroke(4800);
  std::ranges::copy(tone(80, 0.8, 9600), std::back_inserter(stroke));
  const auto first = [&](double punch) {
    const auto heard = through(stroke, audio::hold_back(80_Hz, {.ratio = 10, .punch = punch}));
    double power = 0;
    for (std::size_t i = 4800; i < 9600; ++i)
      power += static_cast<double>(heard[i]) * heard[i];
    return power;
  };
  CHECK(first(1) > 1.2 * first(0));
  CHECK(first(0.5) > first(0));
  CHECK(first(1) > first(0.5));
}
TEST_CASE("hold_back: after a change it is what a band is that always ran so") {
  const auto old = audio::hold_back(73_Hz, {.q = 1.5, .threshold = -24_dB, .ratio = 10});
  const auto fresh =
      audio::hold_back(90_Hz, {.q = 1, .threshold = -30_dB, .ratio = 4, .most = 9_dB});
  auto changed = tone(73, 0.5, 192000), always = changed;
  audio::chain one{audio::mono(rate), old}, two{audio::mono(rate), fresh};
  two.process(always);
  one.process(std::span(changed).first(48000));
  CHECK(one.set(fresh));
  one.process(std::span(changed).subspan(48000));
  double most = 0;
  for (std::size_t i = 144000; i < changed.size(); ++i)
    most = std::max(most, std::fabs(static_cast<double>(changed[i]) - always[i]));
  CHECK(most < 0.0005);
  // The old setting is heard until the filter has settled: 7 times 1.5 / (pi * 73) seconds.
  const auto alone = through(tone(73, 0.5, 192000), old);
  CHECK(std::memcmp(changed.data(), alone.data(), 49000 * sizeof(float)) == 0);
  CHECK(std::memcmp(changed.data(), alone.data(), 60000 * sizeof(float)) != 0);
}
TEST_CASE("hold_back: a change goes on from how far the band is down") {
  // So slow a band would need seconds to be down again.
  audio::holding slow{.ratio = 10, .attack = audio::duration(2), .release = audio::duration(2)};
  const auto sound = tone(73, 0.5, 960000);
  auto heard = sound;
  audio::chain one{audio::mono(rate), audio::hold_back(73_Hz, slow)};
  one.process(std::span(heard).first(900000));
  slow.ratio = 9;
  CHECK(one.set(audio::hold_back(73_Hz, slow)));
  one.process(std::span(heard).subspan(900000));
  const std::span<const float> all(heard);
  const double before = db(height(all.first(900000), 73) / 0.5);
  CHECK(before < -10);
  CHECK(std::fabs(db(height(all.first(930000), 73, 9600) / 0.5) - before) < 0.5);
}
TEST_CASE("hold_back: a sound that dies away ends in nothing, not in numbers that are slow") {
  double least = 1;
  bool late = false, nothing = true;
  const auto watch = [&](double x) noexcept { // what a `float` cannot show
    least = x != 0 ? std::min(least, std::fabs(x)) : least;
    nothing = nothing && (!late || x == 0);
    return x;
  };
  audio::chain runs{audio::mono(rate),
                    audio::hold_back(73_Hz, {.q = 1, .ratio = 10, .release = audio::duration(5)}),
                    watch};
  auto sound = tone(73, 0.8, 48000);
  sound.resize(192000);
  runs.process(std::span(sound).first(144000));
  late = true;
  runs.process(std::span(sound).subspan(144000));
  CHECK(least < 1e-50);
  CHECK(nothing);
}
TEST_CASE("hold_back: a sound louder than any number's square is held as far as it goes") {
  auto sound = tone(80, 0.5, 96000);
  // A function may give what a `float` can hold, 1e30 here, and 22 gains make 1e162 of it.
  const auto up = [](double x) noexcept { return x * 1e30; };
  const auto down = [](double x) noexcept { return x * 1e-162; };
  const auto g = audio::gain(120_dB);
  audio::chain runs{audio::mono(rate),
                    up,
                    g,
                    g,
                    g,
                    g,
                    g,
                    g,
                    g,
                    g,
                    g,
                    g,
                    g,
                    g,
                    g,
                    g,
                    g,
                    g,
                    g,
                    g,
                    g,
                    g,
                    g,
                    g,
                    audio::hold_back(80_Hz, {.most = 6_dB}),
                    down};
  runs.process(sound);
  CHECK(std::fabs(db(height(sound, 80) / 0.5) + 6) < 0.01);
}
TEST_CASE("hold_back: a change at any place of the sound, and of a change, does not click") {
  const auto old = audio::hold_back(73_Hz, {.q = 1.5, .ratio = 10});
  const auto fresh = audio::hold_back(120_Hz, {.threshold = -40_dB, .ratio = 4});
  const double own = signals::step(tone(73, 0.5, 2000));
  for (std::size_t at = 48000; at < 48700; at += 97)
    for (const std::size_t wait : {std::size_t{40}, std::size_t{1500}, std::size_t{4000}}) {
      auto sound = tone(73, 0.5, 96000);
      const std::span<float> all(sound);
      audio::chain one{audio::mono(rate), old};
      one.process(all.first(at));
      CHECK(one.set(fresh));
      one.process(all.subspan(at, wait));
      CHECK(one.set(old));
      CHECK(one.set(audio::hold_back(60_Hz)));
      one.process(all.subspan(at + wait));
      CHECK(signals::step(all.subspan(40000)) < 1.02 * own);
    }
}
TEST_CASE("hold_back: the last of several wishes wins, and an equal one is nothing") {
  const auto a = audio::hold_back(73_Hz, {.ratio = 10}), b = audio::hold_back(90_Hz);
  const auto c = audio::hold_back(100_Hz, {.threshold = -36_dB});
  auto one = tone(80, 0.5, 192000), two = one;
  audio::chain many{audio::mono(rate), a}, single{audio::mono(rate), c};
  many.process(std::span(one).first(1000));
  CHECK(many.set(a));
  CHECK(many.set(b));
  CHECK(many.set(a));
  CHECK(many.set(c));
  many.process(std::span(one).subspan(1000));
  single.process(two);
  CHECK(std::fabs(db(height(one, 80) / height(two, 80))) < 0.001);
}
TEST_CASE("hold_back: the same bits in pieces of any size, and silence ends in zeros") {
  auto sound = tone(73, 0.5, 48000);
  sound.resize(480000); // nine seconds of silence
  auto one = sound, two = sound;
  audio::chain whole{audio::mono(rate), audio::hold_back(73_Hz, {.ratio = 10})};
  auto pieces = whole;
  whole.process(one);
  std::span<float> left(two);
  for (std::size_t size = 1; !left.empty(); size = size % 97 + 1) {
    const auto piece = left.first(std::min(size, left.size()));
    pieces.process(piece);
    left = left.subspan(piece.size());
  }
  CHECK(std::memcmp(one.data(), two.data(), one.size() * sizeof(float)) == 0);
  CHECK(std::ranges::all_of(std::span(one).last(1000), [](float x) { return x == 0; }));
  // It has forgotten the loud tone: a quiet one goes through as it is.
  const auto quiet = tone(73, 0.01, 4800);
  auto heard = quiet;
  whole.process(heard);
  CHECK(std::memcmp(heard.data(), quiet.data(), quiet.size() * sizeof(float)) == 0);
}
TEST_CASE("hold_back: sounds beyond all bounds stay finite, and do not stay") {
  std::vector<float> wild(4800, std::numeric_limits<float>::max());
  for (std::size_t i = 0; i < wild.size(); i += 3)
    wild[i] = i % 2 == 0 ? -wild[i] : std::numeric_limits<float>::quiet_NaN();
  // 10^164 on the way in, whose square is more than a `double` can hold.
  const auto louder = audio::gain(120_dB);
  audio::chain runs{audio::mono(rate),
                    louder,
                    louder,
                    louder,
                    louder,
                    louder,
                    louder,
                    louder,
                    louder,
                    louder,
                    louder,
                    louder,
                    louder,
                    louder,
                    louder,
                    louder,
                    louder,
                    louder,
                    louder,
                    louder,
                    louder,
                    audio::hold_back(1_kHz)};
  runs.process(wild);
  CHECK(std::ranges::all_of(wild, [](float x) { return std::isfinite(x); }));
  std::vector<float> silence(96000);
  runs.process(silence);
  CHECK(std::ranges::all_of(silence, [](float x) { return std::isfinite(x); }));
}
TEST_CASE("hold_back: a short notice catches a note that a long one lets pass") {
  const auto after = [](audio::duration notice) {
    const auto heard =
        through(tone(80, 0.6, 4800), audio::hold_back(80_Hz, {.q = 1.5,
                                                              .ratio = 10,
                                                              .punch = 0,
                                                              .attack = audio::duration(0.005),
                                                              .notice = notice}));
    return db(height(heard, 80, 1200) / 0.6); // from 75 to 100 ms after it began
  };
  CHECK(after(audio::duration(0.03)) < -14);
  CHECK(after(audio::duration(0.5)) > after(audio::duration(0.03)) + 2);
}
TEST_CASE("hold_back: the named beginnings are those of audio-dynamics") {
  namespace dynamics = vtr::audio_dynamics;
  const auto same = [](double hz, audio::holding how, const dynamics::config& there) {
    // Two notes and a pause, in the band and beside it.
    auto sound = tone(hz, 0.7, 9600);
    std::ranges::copy(tone(hz * 1.5, 0.4, 9600), std::back_inserter(sound));
    sound.resize(24000);
    std::ranges::copy(tone(hz, 0.5, 9600), std::back_inserter(sound));
    const auto heard = through(sound, audio::hold_back(audio::hertz(hz), how));
    const auto plan = dynamics::prepare(rate, there);
    REQUIRE(plan);
    dynamics::workspace<1> memory;
    dynamics::processor band;
    REQUIRE(band.bind(*plan, {.channels = 1}, memory));
    double most = 0, changed = 0;
    for (std::size_t i = 0; i < sound.size(); ++i) {
      double sample = static_cast<double>(sound[i]);
      REQUIRE(band.process(std::span(&sample, 1)));
      most = std::max(most, std::fabs(sample - static_cast<double>(heard[i])));
      changed = std::max(changed, std::fabs(sample - static_cast<double>(sound[i])));
    }
    CHECK(changed > 0.2); // it does hold something back
    CHECK(most < 0.0015); // the two thresholds are 0.01 dB apart
  };
  same(73, audio::holding::bass_notes(), dynamics::config::bass_notes(73));
  same(6000, audio::holding::hiss(), dynamics::config::hiss());
}
TEST_CASE("hold_back: turned says how far the band is down, for a display") {
  const audio::holding how{.q = 1.5, .threshold = -24_dB, .ratio = 10};
  for (const double in : {-30.0, -14.0, -4.0}) {
    audio::chain runs{audio::mono(rate), audio::hold_back(80_Hz, how)};
    CHECK_EQ(runs.turned<audio::held_band>().value, 0.0); // nothing was heard yet
    auto sound = tone(80, std::pow(10, in / 20), 96000);
    runs.process(sound);
    const double down = runs.turned<audio::held_band>().value;
    CHECK(std::fabs(down - (in < -27 ? 0 : -0.9 * (in + 24))) < 0.2);
    std::vector<float> silence(96000);
    runs.process(silence);
    CHECK(runs.turned<audio::held_band>().value > -0.01); // and it comes back
  }
  // Of two bands each has its own, by its place.
  audio::chain two{audio::mono(rate), audio::hold_back(80_Hz, how), audio::gain(0_dB),
                   audio::hold_back(3_kHz, how)};
  auto deep = tone(80, 0.6, 96000);
  two.process(deep);
  CHECK(two.turned<0>().value < -10);
  CHECK_EQ(two.turned<2>().value, 0.0);
}
TEST_CASE("hold_back: config_of is the same band for a cascade of audio-dynamics") {
  namespace dynamics = vtr::audio_dynamics;
  const auto band = audio::hold_back(90_Hz, {.q = 1.2,
                                             .threshold = -20_dB,
                                             .ratio = 5,
                                             .knee = 4_dB,
                                             .most = 9_dB,
                                             .punch = 0.3,
                                             .attack = audio::duration(0.02),
                                             .release = audio::duration(0.2),
                                             .notice = audio::duration(0.012)});
  auto sound = tone(90, 0.6, 24000);
  sound.resize(36000);
  const auto heard = through(sound, band);
  const auto plan = dynamics::prepare(rate, audio::config_of(band));
  REQUIRE(plan);
  dynamics::workspace<1> memory;
  dynamics::processor runs;
  REQUIRE(runs.bind(*plan, {.channels = 1}, memory));
  double most = 0, changed = 0;
  for (std::size_t i = 0; i < sound.size(); ++i) {
    double sample = static_cast<double>(sound[i]);
    REQUIRE(runs.process(std::span(&sample, 1)));
    most = std::max(most, std::fabs(sample - static_cast<double>(heard[i])));
    changed = std::max(changed, std::fabs(sample - static_cast<double>(sound[i])));
  }
  CHECK(changed > 0.2);
  CHECK(most < 1e-7); // but for the rounding to a `float`
}
TEST_CASE("hold_back: a setting that cannot be is refused by name, and the old one stays") {
  using audio::error;
  audio::chain room{audio::mono(8000), audio::hold_back(100_Hz)};
  const auto set = [&](audio::hertz at, audio::holding how = {}) {
    const auto done = room.set(audio::hold_back(at, how));
    return done ? -1 : static_cast<int>(done.error());
  };
  const int pitch = static_cast<int>(error::pitch), setting = static_cast<int>(error::setting);
  const double nan = std::numeric_limits<double>::quiet_NaN();
  CHECK_EQ(set(3999_Hz), -1);
  CHECK_EQ(set(4_kHz), pitch);
  CHECK_EQ(set(0_Hz), setting);
  CHECK_EQ(set(audio::hertz(nan)), setting);
  CHECK_EQ(set(100_Hz, {.q = 0}), setting);
  CHECK_EQ(set(100_Hz, {.q = 1000}), -1);
  CHECK_EQ(set(100_Hz, {.q = 1001}), setting);
  CHECK_EQ(set(100_Hz, {.threshold = audio::decibels(nan)}), setting);
  CHECK_EQ(set(100_Hz, {.threshold = 121_dB}), setting);
  CHECK_EQ(set(100_Hz, {.ratio = 0.9}), setting);
  CHECK_EQ(set(100_Hz, {.ratio = 1}), -1);
  CHECK_EQ(set(100_Hz, {.knee = -1_dB}), setting);
  CHECK_EQ(set(100_Hz, {.knee = 0_dB}), -1);
  CHECK_EQ(set(100_Hz, {.most = 121_dB}), setting);
  CHECK_EQ(set(100_Hz, {.punch = 1.1}), setting);
  CHECK_EQ(set(100_Hz, {.attack = audio::duration(0)}), setting);
  CHECK_EQ(set(100_Hz, {.release = audio::duration(61)}), setting);
  CHECK_EQ(set(100_Hz, {.notice = audio::duration(0)}), setting);

  const auto no =
      audio::chain_for(vtr::audio_sample::sound(audio::mono(8000), 1), audio::hold_back(5_kHz));
  CHECK(!no);
  if (!no)
    CHECK_EQ(std::string_view(describe(no.error())),
             "the held band at 5000 Hz needs more than 10000 samples a second, and this sound "
             "has 8000");
}
