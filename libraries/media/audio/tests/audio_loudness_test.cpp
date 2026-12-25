// `loudness_of` and `true_peak_of` against the meters that they use, and what they refuse.
#include "signals.hpp"

#include <limits>
#include <vtr/audio/loudness.hpp>
#include <vtr/audio_sample/sound.hpp>
#include <vtr/testing/testing.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;
using vtr::audio_meter::error;
using vtr::audio_sample::sound;

namespace {
sound tone(double rate, unsigned channels, double size, double seconds = 2) {
  sound made(audio::layout<8>{rate, channels}, seconds);
  made.samples = signals::tone(rate, 997, size, made.frames(), channels);
  return made;
}
} // namespace

TEST_CASE("loudness_of: a sound turned by the difference has the loudness that was asked for") {
  for (const unsigned channels : {1u, 2u}) {
    auto song = tone(44100, channels, 0.02);
    const auto before = audio::loudness_of(song);
    REQUIRE(before);
    CHECK(std::fabs(before->value - (channels == 1 ? -36.99 : -33.98)) < 0.01);
    REQUIRE(audio::apply(song, audio::gain(-16_LUFS - *before)));
    const auto after = audio::loudness_of(song);
    REQUIRE(after);
    CHECK(std::fabs(after->value + 16) < 0.001);
  }
}

TEST_CASE("loudness_of: what has no loudness is refused, each with its reason") {
  const auto refused = [](const sound& song) {
    const auto heard = audio::loudness_of(song);
    return heard ? error::unbound : heard.error();
  };
  CHECK(refused(sound(audio::stereo(48000), 0)) == error::no_loudness);
  CHECK(refused(tone(48000, 2, 0.5, 0.39)) == error::no_loudness);
  CHECK(refused(sound(audio::stereo(48000), 3)) == error::no_loudness);
  CHECK(refused(tone(7000, 2, 0.5)) == error::invalid_rate);
  CHECK(refused(tone(48000, 6, 0.5)) == error::unnamed_speakers);
  auto none = tone(48000, 2, 0.5);
  none.channels = 0;
  CHECK(refused(none) == error::invalid_channels);
}

TEST_CASE("loudness_of: more channels are measured when each is named") {
  const auto film = tone(48000, 6, 0.1);
  const auto heard = audio::loudness_of(film, audio::surround_5_1(48000));
  REQUIRE(heard);
  // Three channels of the weight 1 and two of 1.41; a full tone in one is -3.01 LUFS.
  CHECK(std::fabs(heard->value - (-3.01 - 20 + 10 * std::log10(3 + 2 * 1.41))) < 0.01);
  CHECK(audio::loudness_of(film, audio::surround_7_1(48000)) ==
        std::unexpected(error::unnamed_speakers));
  CHECK(audio::loudness_of(film, audio::surround_5_1(44100)) ==
        std::unexpected(error::invalid_rate));
  auto wrong = audio::surround_5_1(48000);
  wrong.weights[2] = -1;
  CHECK(audio::loudness_of(film, wrong) == std::unexpected(error::unnamed_speakers));
}

TEST_CASE("true_peak_of: the highest of all channels, to the end, whatever the form") {
  for (const unsigned channels : {1u, 2u, 11u}) {
    sound song;
    song.channels = channels;
    song.samples.assign(std::size_t{100} * channels, 0.0f);
    // Two samples of 1 at the end of the last channel: 4 / pi between them.
    song.samples[song.samples.size() - 1] = song.samples[song.samples.size() - 1 - channels] = 1;
    CHECK(std::fabs(audio::true_peak_of(song).value - 20 * std::log10(4 / std::numbers::pi)) < 0.1);
  }
  // A channel does not ring into the next one: the same peak in both reads as in one.
  auto both = tone(48000, 2, 0.5, 0.1), one = tone(48000, 1, 0.5, 0.1);
  CHECK_EQ(audio::true_peak_of(both).value, audio::true_peak_of(one).value);
  one.samples.push_back(std::numeric_limits<float>::quiet_NaN());
  CHECK(std::isfinite(audio::true_peak_of(one).value));

  CHECK_EQ(audio::true_peak_of(sound()).value, -120.0);
  auto odd = tone(48000, 1, 0.5, 0.1);
  odd.rate = 0;
  odd.channels = 0;
  // The tone breaks off, which rings a little.
  CHECK(std::fabs(audio::true_peak_of(odd).value + 6.02) < 0.5);
}
