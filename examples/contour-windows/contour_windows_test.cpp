// contour_effect.dll within the test's engine, against the enhancer itself.
#include "contour_effect.hpp"

#include <algorithm>
#include <cmath>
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
  audio::chain itself{audio::stereo(48000), vtr::contour::enhancer{}};
  auto want = noise(96000), got = want;
  itself.process(want);
  for (std::size_t at = 0; at < got.size(); at += 960)
    CHECK(!through.process(std::span(got).subspan(at, 960)));
  CHECK(got == want);
}

TEST_CASE("contour: its knobs are heard, in decibels") {
  engine through = contour();
  settings<contour_effect> knobs(through.store());
  through.start({.rate = 48000, .channels = 2});
  CHECK(std::fabs(lift(through, 60) - 5) < 0.3);
  CHECK(std::fabs(lift(through, 16000) - 4) < 0.3);
  knobs.save({.bass = -6, .treble = 1});
  CHECK(std::fabs(lift(through, 60) + 6) < 0.3);
  CHECK(std::fabs(lift(through, 16000) - 1) < 0.3);
  knobs.set_strength(0);
  CHECK(std::fabs(lift(through, 60)) < 0.001);
  knobs.set_strength(1);
  knobs.save({.bass = 5});
  const double loud = lift(through, 60, 0.9F);
  knobs.save({.bass = 5, .hold = true});
  CHECK(lift(through, 60, 0.9F) < loud - 2);
}

TEST_CASE("contour: every corner of the knobs is taken, at each rate of a sound card") {
  engine through = contour();
  settings<contour_effect> knobs(through.store());
  for (const double rate : {44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0}) {
    through.start({.rate = rate, .channels = 2});
    CHECK(through.can_switch());
    const auto lines = through.log().size();
    for (const double bass : {-11.7, 0.0, 5.5})
      for (const double treble : {0.0, 6.4})
        for (const bool hold : {false, true}) {
          knobs.save({.bass = bass, .treble = treble, .hold = hold});
          auto block = noise(1920);
          through.process(block);
          CHECK(std::ranges::all_of(block, [](float x) { return std::fabs(x) < 4; }));
        }
    CHECK_EQ(through.log().size(), lines); // a refusal would be there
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
