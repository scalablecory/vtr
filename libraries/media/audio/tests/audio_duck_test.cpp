// A sound that makes room for another one: how far, how fast, and for which other sounds.
#include "signals.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <span>
#include <vector>
#include <vtr/audio/chain.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;

namespace {
constexpr double rate = 48000;

double db(double factor) { return 20 * std::log10(factor); }
// A sound of ones after it has made room for `voice`: the gain of each frame.
std::vector<float> gains(std::span<const float> voice, audio::duck how = {}) {
  std::vector<float> ones(voice.size(), 1.0f);
  audio::chain music{audio::mono(rate), how};
  CHECK_EQ(music.process(ones, voice), std::size_t{0});
  return ones;
}
} // namespace

TEST_CASE("duck: a loud voice turns the music down by what was asked for, and no more") {
  for (const double by : {0.0, 6.0, 12.0, 30.0}) {
    const auto heard = gains(signals::tone(rate, 300, 0.9, 96000), {.by = audio::decibels(by)});
    CHECK(std::fabs(db(static_cast<double>(heard.back())) + by) < 1e-4);
    CHECK(*std::ranges::min_element(heard) >= std::pow(10, -by / 20) - 1e-6);
  }
}
TEST_CASE("duck: what is under the threshold is no voice, and the music stays bit for bit") {
  const auto quiet = gains(signals::tone(rate, 300, 0.003, 48000), {.threshold = -40_dB});
  CHECK(std::ranges::all_of(quiet, [](float g) { return g == 1; }));
  const auto louder = gains(signals::tone(rate, 300, 0.1, 96000), {.threshold = -40_dB});
  CHECK(std::fabs(db(static_cast<double>(louder.back())) + 12) < 1e-4);
}
TEST_CASE("duck: down in the attack, and up again in the release after the voice") {
  auto voice = signals::tone(rate, 1000, 0.9, 48000);
  voice.resize(4 * 48000); // then silence
  const auto heard =
      gains(voice, {.by = 12_dB, .attack = audio::duration(0.05), .release = audio::duration(0.4)});
  // 63 % of the way: 7.58 of 12 dB after 50 ms.
  CHECK(std::fabs(db(static_cast<double>(heard[2400])) + 7.58) < 0.2);
  // The level is held for 12.5 to 25 ms; then 37 % are left after 400 ms.
  const double low = db(static_cast<double>(heard[48000 + 600 + 19200]));
  const double high = db(static_cast<double>(heard[48000 + 1200 + 19200]));
  CHECK(low <= -4.41 && high >= -4.42);
  CHECK(heard.back() > 0.99f);
}
TEST_CASE("duck: a voice in one channel or in all makes room in every channel alike") {
  const auto voice = signals::tone(rate, 300, 0.5, 9600);
  std::vector<float> right(2 * voice.size()); // the voice on the right, nothing on the left
  for (std::size_t i = 0; i < voice.size(); ++i)
    right[2 * i + 1] = voice[i];
  std::vector<float> one(2 * voice.size()), two;
  for (std::size_t i = 0; i < one.size(); ++i)
    one[i] = i % 2 ? 0.25f : -0.5f;
  two = one;
  audio::chain first{audio::stereo(rate), audio::duck{}}, second = first;
  first.process(one, voice);
  second.process(two, right);
  CHECK(one == two);
  CHECK(std::fabs(one[19198]) < 0.2f);
  bool alike = true;
  for (std::size_t i = 0; i < one.size(); i += 2)
    alike = alike && one[i] == -2 * one[i + 1];
  CHECK(alike);
}
TEST_CASE("duck: a voice that turns its wave over, or is only on the left, counts as much") {
  const auto voice = signals::tone(rate, 300, 0.5, 9600);
  std::vector<float> over(voice), left(2 * voice.size()), ones(2 * voice.size(), 1.0f);
  for (std::size_t i = 0; i < voice.size(); ++i) {
    over[i] = -voice[i];
    left[2 * i] = voice[i];
  }
  const auto one = gains(voice);
  CHECK(one == gains(over));
  audio::chain music{audio::stereo(rate), audio::duck{}};
  music.process(ones, left);
  CHECK_EQ(ones[19198], one[9599]);
}
TEST_CASE("duck: the same bits in pieces of any size, also with other effects around it") {
  auto voice = signals::tone(rate, 700, 0.4, 5000);
  for (std::size_t i = 0; i < voice.size(); ++i) // louder and louder: each piece is another
    voice[i] *= static_cast<float>(i) / 5000;
  const auto before = signals::tone(rate, 90, 0.5, 5000, 2);
  const auto heard = [&](std::size_t piece) {
    audio::chain music{audio::stereo(rate), audio::high_pass(80_Hz), audio::duck{},
                       audio::gain(-3_dB)};
    auto sound = before;
    for (std::size_t at = 0; at < voice.size(); at += piece) {
      const std::size_t count = std::min(piece, voice.size() - at);
      music.process(std::span(sound).subspan(2 * at, 2 * count),
                    std::span(voice).subspan(at, count));
    }
    return sound;
  };
  const auto whole = heard(5000);
  for (const std::size_t piece : {1, 63, 64, 65, 480})
    CHECK(std::memcmp(heard(piece).data(), whole.data(), whole.size() * sizeof(float)) == 0);
}
TEST_CASE("duck: a voice that is no number is silence, and is counted") {
  std::vector<float> voice(4800, std::numeric_limits<float>::quiet_NaN());
  std::vector<float> ones(4800, 1.0f);
  audio::chain music{audio::mono(rate), audio::duck{}};
  CHECK_EQ(music.process(ones, voice), voice.size());
  CHECK(std::ranges::all_of(ones, [](float g) { return g == 1; }));
  std::ranges::fill(voice, std::numeric_limits<float>::infinity());
  music.process(ones, voice);
  CHECK(std::ranges::all_of(ones, [](float g) { return g == 1; }));
}
TEST_CASE("duck: how far it goes changes without a step, and a wrong setting is refused") {
  audio::chain music{audio::mono(rate), audio::duck{.by = 20_dB, .attack = audio::duration(0)}};
  const auto voice = signals::tone(rate, 500, 0.9, 9600);
  std::vector<float> heard(9600, 1.0f);
  music.process(heard, voice);
  CHECK(music.set(audio::duck{.by = 3_dB, .attack = audio::duration(0)}));
  std::vector<float> after(9600, 1.0f);
  music.process(after, voice);
  CHECK(std::fabs(after[0] - heard.back()) < 0.001f);
  CHECK(signals::step(after) < 0.001);
  for (const audio::duck wrong :
       {audio::duck{.by = -1_dB}, audio::duck{.by = 121_dB}, audio::duck{.threshold = 121_dB},
        audio::duck{.attack = audio::duration(-1)}, audio::duck{.release = audio::duration(61)}})
    CHECK(music.set(wrong) ==
          std::expected<void, audio::error>(std::unexpected(audio::error::setting)));
}
TEST_CASE("duck: another sound that is longer or shorter than the block panics") {
  CHECK(vtr::testing::panics([] {
    audio::chain music{audio::stereo(rate), audio::duck{}};
    std::vector<float> block(20), voice(11);
    music.process(block, voice);
  }));
}
