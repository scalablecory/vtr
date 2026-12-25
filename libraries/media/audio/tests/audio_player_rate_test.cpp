// A player and sounds with other sample rates than its own.
#include "signals.hpp"
#include <algorithm>
#include <cstdint>
#include <expected>
#include <limits>
#include <span>
#include <vector>
#include <vtr/audio/player.hpp>
#include <vtr/audio/rate.hpp>
#include <vtr/audio_sample/sound.hpp>
#include <vtr/testing/testing.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;
using signals::tone;
using vtr::audio_sample::sound;

namespace {
sound recording(double rate, std::vector<float> samples, unsigned channels = 1) {
  sound made;
  made.rate = rate;
  made.channels = channels;
  made.samples = std::move(samples);
  return made;
}
template <class Player>
std::vector<float> next(Player& from, std::size_t frames) {
  std::vector<float> block(frames * from.form().channels, 9.0F);
  from.fill(block);
  return block;
}
const auto no_rate = std::expected<void, audio::error>(std::unexpected(audio::error::other_rate));
} // namespace

TEST_CASE("player: a sound with another rate is heard as `to_rate` would make it, and at once") {
  for (const double rate : {8000., 44100., 96000.})
    for (const unsigned channels : {1u, 2u}) {
      const auto song = recording(
          rate, tone(rate, 440, 0.5, static_cast<std::size_t>(rate / 10), channels), channels);
      auto right = song;
      REQUIRE(audio::apply(right, audio::to_rate(48_kHz)));
      audio::player to(audio::stereo(48000));
      REQUIRE(to.play(song));
      bool same = true;
      const auto heard = next(to, right.frames());
      for (std::size_t i = 0; i < heard.size(); ++i)
        same = same && heard[i] == right.samples[channels == 1 ? i / 2 : i];
      CHECK(same);
      CHECK(!to.playing()); // it has ended with its last frame
      CHECK(next(to, 3) == std::vector<float>(6));
    }
}
TEST_CASE("player: a loop with another rate goes on without a seam") {
  // 441 frames are ten waves, so the loop is one tone.
  const auto loop = recording(44100, tone(44100, 1000, 0.5, 441));
  audio::player to(audio::mono(48000));
  REQUIRE(to.play(loop, {.again = true}));
  const auto heard = next(to, 48000);
  const auto right = tone(48000, 1000, 0.5, 48000);
  double off = 0;
  for (std::size_t i = 200; i < heard.size(); ++i) // after the click at the beginning
    off = std::max(off, std::fabs(static_cast<double>(heard[i] - right[i])));
  CHECK(off < 1e-6);
  CHECK(to.playing());
  // The shortest loop there is: many turns for each frame.
  const auto tiny = recording(96000, {0.005F});
  audio::player low(audio::mono(1000));
  REQUIRE(low.play(tiny, {.again = true}));
  CHECK(std::fabs(static_cast<double>(next(low, 1000)[999]) - 0.005) < 1e-6);
}
TEST_CASE("player: sounds of two rates fade into one another") {
  // The left channel has only the old sound, and the right one only the new.
  sound left(audio::stereo(44100), 3), right(audio::stereo(48000), 3);
  for (std::size_t i = 0; i < left.samples.size(); i += 2)
    left.samples[i] = 0.5F;
  for (std::size_t i = 0; i < right.samples.size(); i += 2)
    right.samples[i + 1] = 0.5F;
  audio::player to(audio::stereo(48000));
  REQUIRE(to.play(left));
  next(to, 9600);
  REQUIRE(to.fade_to(right, audio::duration(0.1)));
  const auto heard = next(to, 5000);
  double off = 0;
  for (std::size_t i = 0; i < 5000; ++i) {
    const double old = heard[2 * i], fresh = heard[2 * i + 1];
    off = std::max(off, std::fabs(old * old + fresh * fresh - 0.25));
  }
  CHECK(off < 1e-6);
  CHECK_EQ(heard[2 * 4999], 0.0F);
  CHECK_EQ(heard[2 * 4999 + 1], 0.5F);
}
TEST_CASE("player: the same presses give the same samples in blocks of any size, at any rate") {
  const auto one = recording(44100, tone(44100, 300, 0.5, 3000)),
             two = recording(8000, tone(8000, 200, 0.4, 700));
  const auto run = [&](std::size_t piece) {
    audio::player to(audio::mono(48000));
    std::vector<float> all;
    const auto hear = [&](std::size_t frames) {
      for (std::size_t left = frames; left > 0;) {
        const std::size_t count = std::min(piece, left);
        const auto block = next(to, count);
        all.insert(all.end(), block.begin(), block.end());
        left -= count;
      }
    };
    CHECK(to.play(one, {.again = true}));
    hear(1000);
    CHECK(to.fade_to(two, audio::duration(0.02)));
    hear(2000);
    CHECK(to.fade_to(one, audio::duration(0.03)));
    CHECK(to.fade_to(two, audio::duration(0.03), {.again = true}));
    CHECK(to.fade_to(one, audio::duration(0.03)));
    hear(5000);
    return all;
  };
  const auto whole = run(100000);
  for (const std::size_t piece : {1u, 64u, 480u})
    CHECK(run(piece) == whole);
}
TEST_CASE("player: a broken sample of a sound with another rate is silence, and counted once") {
  auto song = recording(44100, std::vector<float>(1000, 0.005F));
  song.samples[100] = std::numeric_limits<float>::quiet_NaN();
  audio::player to(audio::stereo(48000));
  REQUIRE(to.play(song));
  std::vector<float> block(2 * 2000);
  CHECK_EQ(to.fill(block), std::size_t{1});
  CHECK(std::ranges::all_of(block, [](float one) { return std::fabs(one) < 0.01F; }));
}
TEST_CASE("player: with same_rate every other rate is refused, and it needs no memory for one") {
  const auto song = recording(44100, tone(44100, 440, 0.5, 100));
  audio::player<2, audio::same_rate> small(audio::stereo(48000));
  CHECK(small.play(song) == no_rate);
  CHECK(small.fade_to(song, audio::duration(1)) == no_rate);
  CHECK(!small.playing());
  const auto fits = recording(48000, song.samples);
  CHECK(small.play(fits));
  CHECK_EQ(next(small, 100)[2 * 99], fits.samples[99]);
  CHECK(sizeof(small) < 1000);
  CHECK(sizeof(audio::player<2>) < 16000);
}
TEST_CASE("player: a rate that cannot be is refused, and nothing changes") {
  auto song = recording(48000, tone(48000, 440, 0.5, 1000));
  audio::player to(audio::mono(48000));
  REQUIRE(to.play(song));
  auto wrong = song;
  for (const double rate : {0., -1., 100., 5e6, std::numeric_limits<double>::infinity(),
                            std::numeric_limits<double>::quiet_NaN()}) {
    wrong.rate = rate;
    CHECK(to.play(wrong) == no_rate);
  }
  CHECK(next(to, 1000) == song.samples);
}
