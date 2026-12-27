// contour_effect.dll within the test's engine, against the enhancer itself.
#include "contour_effect.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>
#include <tuple>
#include <utility>
#include <vector>
#include <vtr/audio/chain.hpp>
#include <vtr/audio_effect/settings.hpp>
#include <vtr/audio_effect/testing/engine.hpp>
#include <vtr/testing/testing.hpp>

namespace {
namespace audio = vtr::audio;
using vtr::audio_effect::settings;
using vtr::audio_effect::testing::engine;

engine contour() { return {"contour_effect.dll", contour_effect::about.id}; }

std::vector<float> noise(std::size_t samples) {
  std::vector<float> made(samples);
  std::uint32_t state = 1;
  for (float& sample : made) {
    state = state * 1664525u + 1013904223u;
    sample = static_cast<float>(static_cast<std::int32_t>(state)) * 0x1p-32F;
  }
  return made;
}
// Two seconds of a note at 50 Hz that is struck every half second and dies away.
std::vector<float> blows(double rate, unsigned channels) {
  std::vector<float> made;
  for (int frame = 0; frame < 2 * static_cast<int>(rate); ++frame) {
    const double since = std::fmod(frame / rate, 0.5);
    const double wave = std::exp(-6 * since) * std::sin(6.283185307179586 * 50 * since);
    made.insert(made.end(), channels, static_cast<float>(0.5 * wave));
  }
  return made;
}
float apart(std::span<const float> one, std::span<const float> other) {
  float most = 0;
  for (std::size_t i = 0; i < one.size(); ++i)
    most = std::max(most, std::fabs(one[i] - other[i]));
  return most;
}
// The level of a tone, in decibels of its own, once everything has settled.
double lift(engine& through, double hz, float level = 0.1F) {
  double in = 0, out = 0;
  std::vector<float> block(960);
  for (int n = 0, frame = 0; n < 200; ++n) {
    for (std::size_t i = 0; i < block.size(); i += 2, ++frame)
      block[i] = block[i + 1] =
          level * static_cast<float>(std::sin(6.283185307179586 * hz * frame / 48000));
    const auto before = block;
    through.process(block);
    for (std::size_t i = 0; n >= 100 && i < block.size(); ++i) {
      in += static_cast<double>(before[i]) * static_cast<double>(before[i]);
      out += static_cast<double>(block[i]) * static_cast<double>(block[i]);
    }
  }
  return 10 * std::log10(out / in);
}
} // namespace

TEST_CASE("contour: the DLL plays the enhancer bit for bit, without a delay") {
  engine through = contour();
  through.start({.rate = 48000, .channels = 2});
  CHECK_EQ(through.delay_ms(), 0.0);
  using vtr::contour::yellow;
  audio::chain itself{audio::stereo(48000), audio::gain(-vtr::contour::room(yellow)), yellow};
  auto want = noise(96000), got = want;
  itself.process(want);
  for (std::size_t at = 0; at < got.size(); at += 960)
    CHECK(!through.process(std::span(got).subspan(at, 960)));
  CHECK(got == want);
}

TEST_CASE("contour: its knobs are heard, and the rest is turned down for them") {
  engine through = contour();
  settings<contour_effect> knobs(through.store());
  through.start({.rate = 48000, .channels = 2});
  CHECK(std::fabs(lift(through, 60) - (8.2 - 8.6)) < 0.1);
  CHECK(std::fabs(lift(through, 1000) + 8.6) < 0.1);
  knobs.save({.bass = 1});
  CHECK(std::fabs(lift(through, 1000) + 14.9) < 0.1);
  // The loudest pitch at full scale stays there: nothing is left to a limiter of Windows.
  const double loudest = lift(through, 25, 1);
  CHECK(loudest < 0.02 && loudest > -0.2);
  knobs.save({.bass = 0, .treble = 1});
  CHECK(std::fabs(lift(through, 17000, 1)) < 0.05);
  CHECK(std::fabs(lift(through, 1000) + 14.9) < 0.1);
  knobs.save({.bass = 0});
  CHECK(std::fabs(lift(through, 60)) < 0.001);
  knobs.save({.bass = 1});
  knobs.set_strength(0);
  CHECK(std::fabs(lift(through, 60)) < 0.001);
}

TEST_CASE("contour: with movement the DLL plays the library's moving contour bit for bit") {
  for (const double rate : {48000.0, 192000.0})
    for (const double movement : {-1.0, 0.3}) {
      engine through = contour();
      settings<contour_effect>(through.store()).save({.bass = 0.8, .movement = movement});
      through.start({.rate = rate, .channels = 2});
      const vtr::contour::moving how{.bass = 0.8, .movement = movement};
      audio::chain itself{audio::stereo(rate), audio::gain(-vtr::contour::room(how)), how};
      audio::chain still{audio::stereo(rate), audio::gain(-vtr::contour::room(how)),
                         vtr::contour::orange};
      auto want = blows(rate, 2), got = want, unmoved = want;
      itself.process(want);
      still.process(unmoved);
      const std::size_t block = static_cast<std::size_t>(rate / 100) * 2;
      for (std::size_t at = 0; at < got.size(); at += block)
        CHECK(!through.process(std::span(got).subspan(at, block)));
      CHECK(got == want);
      CHECK(apart(want, unmoved) > 0.02F); // so it does move
    }
}

TEST_CASE("contour: at a loud level the DLL plays headroom behind the contour, bit for bit") {
  for (const double movement : {0.0, -1.0}) {
    engine through = contour();
    settings<contour_effect>(through.store())
        .save({.bass = 0.8, .movement = movement, .loud = true});
    through.start({.rate = 48000, .channels = 2});
    CHECK_EQ(through.delay_ms(), 0.0);
    audio::chain itself{audio::stereo(48000),
                        vtr::contour::moving{.bass = 0.8, .movement = movement}, audio::headroom{}};
    auto want = blows(48000, 2);
    for (float& sample : want) // so that it needs more than 3 dB
      sample *= 2;
    auto got = want;
    itself.process(want);
    for (std::size_t at = 0; at < got.size(); at += 960)
      CHECK(!through.process(std::span(got).subspan(at, 960)));
    CHECK(got == want);
    CHECK(*std::ranges::max_element(want) > 1.2F);
  }
}

TEST_CASE("contour: at a loud level a turned knob changes the bass and not the voices") {
  engine through = contour();
  settings<contour_effect> knobs(through.store());
  knobs.save({.loud = true});
  through.start({.rate = 48000, .channels = 2});
  // The softest and the loudest of the voice in 10 ms, for as long as any turn takes.
  int frame = 0;
  const auto voice = [&] {
    std::pair<double, double> both{0, -100};
    for (int n = 0; n < 150; ++n) {
      std::vector<float> block(960);
      double in = 0, out = 0;
      for (std::size_t i = 0; i < block.size(); i += 2, ++frame) {
        const double wave = 0.1 * std::sin(6.283185307179586 * 1000 * frame / 48000);
        block[i] = block[i + 1] = static_cast<float>(wave);
        in += wave * wave;
      }
      through.process(block);
      for (std::size_t i = 0; i < block.size(); i += 2)
        out += static_cast<double>(block[i]) * static_cast<double>(block[i]);
      const double level = 10 * std::log10(out / in);
      both = {std::min(both.first, level), std::max(both.second, level)};
    }
    return both;
  };
  const auto stays = [&](double at) {
    const auto [softest, loudest] = voice();
    CHECK(softest > at - 0.1);
    CHECK(loudest < at + 0.1);
  };
  stays(-3);
  for (const contour_effect turned : {contour_effect{.bass = 1, .loud = true},
                                      {.bass = 0.3, .loud = true},
                                      {.bass = 0.3, .treble = 0, .movement = -1, .loud = true},
                                      {.bass = 0.6, .treble = 0, .movement = 1, .loud = true}}) {
    knobs.save(turned);
    stays(-3);
  }
  // A loud bass makes it sink to where that fits, and the next turn leaves it there.
  CHECK(lift(through, 25, 1) > 3); // over full scale: Windows' limiter is at work
  for (int n = 0; n < 10; ++n)
    (void)lift(through, 25, 1);
  CHECK(std::fabs(lift(through, 25, 1)) < 0.1);
  const double sunk = lift(through, 1000);
  CHECK(sunk < -8);
  knobs.save({.bass = 0.2, .loud = true});
  stays(sunk);
  // With nothing raised, nothing needs room.
  knobs.save({.bass = 0, .loud = true});
  (void)voice();
  stays(0);
}

TEST_CASE("contour: between steady and loud there is no click, and nothing goes over") {
  engine through = contour();
  settings<contour_effect> knobs(through.store());
  through.start({.rate = 48000, .channels = 2});
  double most = 0, bend = 0, one = 0, two = 0, frame = 0;
  for (int n = 0; n < 900; ++n) {
    if (n == 200 || n == 500)
      knobs.save({.loud = n == 200});
    std::vector<float> block(960);
    for (std::size_t i = 0; i < block.size(); i += 2, ++frame)
      block[i] = block[i + 1] = static_cast<float>(
          0.4 * std::min(1.0, frame / 9600) * std::sin(6.283185307179586 * 50 * frame / 48000));
    through.process(block);
    for (std::size_t i = 0; i < block.size(); i += 2) {
      const double now = static_cast<double>(block[i]);
      most = std::max(most, std::fabs(now));
      bend = std::max(bend, std::fabs(now - 2 * one + two));
      two = one;
      one = now;
    }
  }
  CHECK(most > 0.7); // 0.4, 8.4 dB more and 3 less
  CHECK(most <= 1);
  CHECK(bend < 0.0025);
  // And it is as it was before.
  CHECK(std::fabs(lift(through, 1000) + 8.6) < 0.1);
}

TEST_CASE("contour: the movement asks for room as it grows, and none while it stands still") {
  engine through = contour();
  settings<contour_effect> knobs(through.store());
  through.start({.rate = 48000, .channels = 2});
  for (const auto& [bass, movement, softer] : {std::tuple(0.6, 0.0, 8.57),
                                               {0.6, 0.1, 9.80},
                                               {0.6, -0.1, 9.90},
                                               {0.6, 1.0, 17.63},
                                               {0.6, -1.0, 18.63},
                                               {1.0, 0.0, 14.91},
                                               {1.0, 1.0, 18.52},
                                               {1.0, -1.0, 19.52}}) {
    knobs.save({.bass = bass, .movement = movement});
    CHECK(std::fabs(lift(through, 1000) + softer) < 0.1);
  }
}

TEST_CASE("contour: a tone at full scale stays there while any knob is turned, without a click") {
  // Bass and movement, one after the other: some turns while the one before is under way.
  constexpr std::pair<double, double> turns[]{
      {0.6, 0},  {0.6, 1}, {0.6, 0},   {0.6, 0.1}, {0.6, 1}, {0.6, -1}, {0.6, 1}, {0.6, 0},
      {0.6, -1}, {1, -1},  {0.3, 1},   {1, 1},     {1, 0},   {0, 0},    {0, 1},   {0.8, 1},
      {0.8, 0},  {1, 0},   {0.6, 0.5}, {0.6, 1},   {0, 1},   {0.6, 0}};
  for (const double rate : {44100.0, 192000.0})
    for (const double hz : {18.0, 24.0, 38.0, 60.0}) {
      engine through = contour();
      settings<contour_effect> knobs(through.store());
      through.start({.rate = rate, .channels = 2});
      const auto block = static_cast<std::size_t>(rate / 100);
      std::vector<float> sound(2 * block);
      double frame = 0, most = 0, bend = 0, one = 0, two = 0;
      int blocks = 0;
      for (const auto& [bass, movement] : turns) {
        knobs.save({.bass = bass, .movement = movement});
        // 0.13 to 1.21 seconds.
        for (int left = 13 + blocks * 37 % 109; left > 0; --left, ++blocks) {
          for (std::size_t i = 0; i < sound.size(); i += 2, ++frame)
            sound[i] = sound[i + 1] =
                static_cast<float>(std::min(1.0, frame / (0.2 * rate)) *
                                   std::sin(6.283185307179586 * hz * frame / rate));
          through.process(sound);
          for (std::size_t i = 0; i < sound.size(); i += 2) {
            const double now = sound[i];
            most = std::max(most, std::fabs(now));
            bend = std::max(bend, std::fabs(now - 2 * one + two));
            two = one;
            one = now;
          }
        }
      }
      CHECK(most > 0.9);
      CHECK(most < 1.01); // 0.09 dB
      // The gain's 10 ms bend it the most. A step of 1 % of full scale would be 0.01.
      CHECK(bend < 0.0025 * 44100 / rate);
    }
}

TEST_CASE("contour: the turns that need the most room stay below full scale at every moment") {
  struct turn {
    contour_effect from, to;
    double hz; // the pitch that gets the loudest by it
  };
  constexpr turn worst[]{{{0.6, 0, 0.1}, {0.6, 0, 1}, 41.7}, {{0.6, 0, 0.1}, {0.6, 0, 1}, 19.8},
                         {{0.6, 0, 1}, {0.6, 0, 0}, 21.1},   {{1, 0, 0}, {0, 0, 0}, 23.6},
                         {{0.3, 0, 1}, {0.6, 0, 1}, 19.8},   {{1, 0, 1}, {0.3, 0, 1}, 23.6},
                         {{0.6, 0, -1}, {0.6, 0, 1}, 18.9}};
  for (const auto& [from, to, hz] : worst)
    for (int phase = 0; phase < 8; ++phase) {
      engine through = contour();
      settings<contour_effect> knobs(through.store());
      knobs.save(from);
      through.start({.rate = 48000, .channels = 1});
      float most = 0;
      std::vector<float> block(480);
      for (int n = 0, frame = 0; n < 200; ++n) {
        if (n == 100)
          knobs.save(to);
        for (float& sample : block) {
          const double turns = hz * frame / 48000 + phase / 8.0;
          sample = static_cast<float>(std::min(1.0, frame / 9600.0) *
                                      std::sin(6.283185307179586 * turns));
          ++frame;
        }
        through.process(block);
        for (const float sample : block)
          most = std::max(most, std::fabs(sample));
      }
      CHECK(most > 0.9F);
      CHECK(most < 1.01F); // 0.09 dB
    }
}

TEST_CASE("contour: a knob turned in many small steps makes the voices no softer than one turn") {
  const auto softest = [](int steps) {
    engine through = contour();
    settings<contour_effect> knobs(through.store());
    through.start({.rate = 48000, .channels = 2});
    double least = 0;
    for (int n = 0, frame = 0; n < 200; ++n) {
      if (n >= 50 && n < 50 + steps)
        knobs.save({.movement = static_cast<double>(n - 49) / steps});
      std::vector<float> block(960);
      double in = 0, out = 0;
      for (std::size_t i = 0; i < block.size(); i += 2, ++frame) {
        const double wave = 0.1 * std::sin(6.283185307179586 * 1000 * frame / 48000);
        block[i] = block[i + 1] = static_cast<float>(wave);
        in += wave * wave;
      }
      through.process(block);
      for (std::size_t i = 0; i < block.size(); i += 2)
        out += static_cast<double>(block[i]) * static_cast<double>(block[i]);
      least = std::min(least, 10 * std::log10(out / in));
    }
    return least;
  };
  const double at_once = softest(1), slowly = softest(40);
  CHECK(std::fabs(at_once + 17.63 + 1.62) < 0.1); // the room, and a little more on the way
  CHECK(std::fabs(slowly - at_once) < 0.05);
}

TEST_CASE("contour: every corner of the knobs is taken, at each rate of a sound card") {
  engine through = contour();
  settings<contour_effect> knobs(through.store());
  for (const double rate : {44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0}) {
    through.start({.rate = rate, .channels = 2});
    CHECK(through.can_switch());
    const auto lines = through.log().size();
    for (const double bass : {0.0, 0.1, 1.0})
      for (const double treble : {0.0, 1.0})
        for (const double movement : {-1.0, 0.0, 1.0}) {
          knobs.save({.bass = bass, .treble = treble, .movement = movement});
          auto block = noise(1920);
          through.process(block);
          CHECK(std::ranges::all_of(block, [](float x) { return std::fabs(x) < 4; }));
        }
    CHECK_EQ(through.log().size(), lines); // a refusal would be there
  }
}

TEST_CASE("contour: after 10 ms of rubbish it is below full scale again in a tenth of a second") {
  // The loudest samples that still count, without and with those that do not.
  constexpr float whole = std::numeric_limits<float>::max(),
                  none = std::numeric_limits<float>::quiet_NaN();
  for (const double bass : {0.6, 1.0})
    for (const auto& [even, odd] :
         {std::pair{64.0F, 64.0F}, std::pair{64.0F, -64.0F}, std::pair{64.0F, 1e10F},
          std::pair{-whole, 64.0F}, std::pair{none, 64.0F}}) {
      engine hit = contour(), steady = contour();
      for (engine* each : {&hit, &steady}) {
        settings<contour_effect>(each->store()).save({.bass = bass, .treble = 1});
        each->start({.rate = 48000, .channels = 2});
      }
      std::vector<float> bits(960);
      for (std::size_t i = 0; i < bits.size(); ++i)
        bits[i] = i / 2 % 2 == 0 ? even : odd;
      hit.process(bits);
      std::vector<float> nothing(960);
      steady.process(nothing);
      std::size_t loud = 0, other = 0; // frames until it is below full scale, and as undisturbed
      for (std::size_t block = 0; block < 200; ++block) {
        std::vector<float> a(960);
        for (std::size_t i = 0; i < a.size(); ++i)
          a[i] = 0.1F * std::sin(0.05F * static_cast<float>(block * 480 + i / 2));
        auto b = a;
        hit.process(a);
        steady.process(b);
        for (std::size_t i = 0; i < a.size(); ++i) {
          if (std::fabs(a[i]) > 1)
            loud = block * 480 + i / 2 + 1;
          if (std::fabs(a[i] - b[i]) > 0.01F)
            other = block * 480 + i / 2 + 1;
        }
      }
      CHECK(loud > 0); // so the block did reach the filters
      CHECK(loud < 4800);
      CHECK(other < 28800);
    }
}

TEST_CASE("contour: the bass channel of 5.1 is treated as the others are") {
  engine through = contour();
  through.start({.rate = 48000, .channels = 6});
  const auto one = noise(4800);
  std::vector<float> all(6 * one.size());
  for (std::size_t i = 0; i < all.size(); ++i)
    all[i] = one[i / 6];
  CHECK(!through.process(all));
  std::size_t apart = 0;
  for (std::size_t i = 0; i < all.size(); ++i)
    apart += all[i] != all[i - i % 6];
  CHECK_EQ(apart, 0u);
  CHECK(all[6 * 4000] != one[4000]);
}
