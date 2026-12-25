// The limiter: nothing over its ceiling, by the samples and by the meter that reads between
// them, and nothing else changed. And the delay of a chain that has one.
#include "signals.hpp"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <string_view>
#include <vector>
#include <vtr/audio/limiter.hpp>
#include <vtr/audio/loudness.hpp>
#include <vtr/audio_sample/sound.hpp>
#include <vtr/testing/testing.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;
using audio::limiter;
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
struct noises {
  std::uint32_t state = 1;
  double next() noexcept { // from -1 to 1
    state = state * 1664525u + 1013904223u;
    return static_cast<double>(static_cast<std::int32_t>(state)) * 0x1p-31;
  }
};
// Sounds that are hard to hold, for one second each.
std::vector<std::vector<float>> hard(double rate) {
  const auto frames = static_cast<std::size_t>(rate);
  noises from;
  std::vector<float> white(frames), clicks(frames), drums(frames), bursts(frames);
  for (std::size_t i = 0; i < frames; ++i) {
    const double t = static_cast<double>(i) / rate, beat = std::fmod(t, 0.25);
    white[i] = static_cast<float>(3 * from.next());
    clicks[i] = i % 997 == 5 ? 7.0F : 0;
    drums[i] = static_cast<float>(6 * std::exp(-20 * beat) * std::sin(400 * beat) +
                                  std::exp(-300 * beat) * from.next());
    // A pitch whose peaks lie between the samples, that comes and goes at once.
    bursts[i] =
        beat < 0.05 ? static_cast<float>(4 * std::sin(signals::turn * t * 0.37 * rate + 0.3)) : 0;
  }
  return {
      white, clicks, drums, bursts, tone(rate, 50, 2.24, frames), tone(rate, rate / 4, 2, frames)};
}
} // namespace

TEST_CASE("limiter: no sample is over the ceiling, nor what the meter finds between them") {
  for (const double rate : {10000., 44100., 48000., 96000., 192000.})
    for (const audio::decibels ceiling : {audio::decibels(-1), audio::decibels(-20)}) {
      for (const auto& sound : hard(rate)) {
        auto held = recording(rate, sound);
        REQUIRE(audio::apply(held, limiter{.ceiling = ceiling}));
        CHECK(signals::peak(held.samples) <= ceiling.factor());
        const double peak = audio::true_peak_of(held).value;
        CHECK(peak <= ceiling.value + (rate > 10000 ? 0.01 : 0.03));
        CHECK(peak > ceiling.value - 0.3); // and it is used
      }
    }
}
TEST_CASE("limiter: a sound below its ceiling comes out bit for bit, only later") {
  auto in = tone(48000, 1000, 0.8, 5000, 2);
  for (std::size_t i = 1; i < in.size(); i += 2)
    in[i] *= -0.5F; // so that the right channel is another sound
  audio::chain out{audio::stereo(48000), limiter{}};
  CHECK_EQ(out.delay(), std::size_t{88}); // 16 and 1.5 ms
  auto late = in;
  CHECK_EQ(out.process(late), std::size_t{0});
  CHECK(std::ranges::equal(std::span(late).subspan(176), std::span(in).first(in.size() - 176)));
  CHECK(std::ranges::all_of(std::span(late).first(176), [](float one) { return one == 0; }));
  // `apply` takes the delay away again, to the last frame.
  auto song = recording(48000, in, 2);
  REQUIRE(audio::apply(song, limiter{}));
  CHECK(song.samples == in);
  for (const std::size_t frames : {0u, 1u, 87u, 88u, 89u}) {
    const auto part =
        std::vector<float>(in.begin(), in.begin() + static_cast<std::ptrdiff_t>(2 * frames));
    auto brief = recording(48000, part, 2);
    REQUIRE(audio::apply(brief, limiter{}));
    CHECK(brief.samples == part);
  }
}
TEST_CASE("limiter: both channels get the same gain, so what comes from the left stays there") {
  auto both = tone(48000, 300, 3, 48000, 2);
  for (std::size_t i = 1; i < both.size(); i += 2)
    both[i] *= 0.1F;
  auto song = recording(48000, both, 2);
  REQUIRE(audio::apply(song, limiter{}));
  double off = 0;
  for (std::size_t i = 0; i < both.size(); i += 2)
    off =
        std::max(off, std::fabs(static_cast<double>(song.samples[i + 1] - 0.1F * song.samples[i])));
  CHECK(off < 1e-7);
  CHECK(signals::peak(song.samples) < 0.9);
}
TEST_CASE("limiter: a bass that is too loud stays a clean tone") {
  // 50 Hz, 7 dB over full scale. Without its hold the gain would follow each wave, and the
  // pitch at 150 Hz would stand at -40 dB.
  auto song = recording(48000, tone(48000, 50, 2.24, 96000));
  REQUIRE(audio::apply(song, limiter{}));
  const auto late = std::span<const float>(song.samples).subspan(48000, 38400);
  CHECK(std::fabs(signals::level_db(late, 48000, 50) + 1) < 0.02);
  for (const double hz : {100., 150., 200., 250., 350.})
    CHECK(signals::level_db(late, 48000, hz) < -110);
}
TEST_CASE("limiter: the gain is back in the time of its release") {
  auto in = tone(48000, 1000, 0.5, 48000);
  for (std::size_t i = 4800; i < 4848; ++i)
    in[i] *= 4;
  const auto back = [&](audio::duration release) {
    auto song = recording(48000, in);
    REQUIRE(audio::apply(song, limiter{.release = release}));
    // The loudest sample of the millisecond that begins 100 ms after the peak.
    return signals::peak(std::span<const float>(song.samples).subspan(4848 + 480 + 4800, 48)) / 0.5;
  };
  const double down = 1 - std::pow(10, -1 / 20.) / 2;
  CHECK(std::fabs(back(audio::duration(0.1)) - (1 - down * std::exp(-1))) < 0.02);
  CHECK(back(audio::duration(0.01)) > 0.999);
}
TEST_CASE("limiter: the same bits in any pieces, and a new ceiling comes without a step") {
  const auto in = tone(48000, 440, 2, 30000);
  audio::chain one{audio::mono(48000), limiter{}};
  auto whole = in;
  one.process(std::span(whole).first(10000));
  CHECK(one.set(limiter{.ceiling = -12_dB, .release = audio::duration(0.05)}));
  one.process(std::span(whole).subspan(10000, 10000));
  CHECK(one.set(limiter{.ceiling = -3_dB, .release = audio::duration(0.02)}));
  one.process(std::span(whole).subspan(20000));
  CHECK(signals::peak(std::span<const float>(whole).first(10000)) <= std::pow(10, -1 / 20.));
  // After 20 ms and the delay the new one holds.
  CHECK(signals::peak(std::span<const float>(whole).subspan(10000 + 960 + 88, 8900)) <=
        std::pow(10, -12 / 20.));
  CHECK(signals::peak(std::span<const float>(whole).subspan(20000)) <= std::pow(10, -3 / 20.));
  CHECK(signals::peak(std::span<const float>(whole).subspan(28000)) > 0.7);
  CHECK(signals::step(whole) < 2 * signals::step(tone(48000, 440, 0.9, 1000)));
  for (const std::size_t piece : {1u, 63u, 500u}) {
    audio::chain other{audio::mono(48000), limiter{}};
    auto pieces = in;
    for (std::size_t at = 0; at < in.size(); at += piece) {
      if (at == 10000)
        CHECK(other.set(limiter{.ceiling = -12_dB, .release = audio::duration(0.05)}));
      if (at == 20000)
        CHECK(other.set(limiter{.ceiling = -3_dB, .release = audio::duration(0.02)}));
      const std::size_t next = at < 10000 ? 10000 : at < 20000 ? 20000 : 30000;
      const std::size_t count = std::min(piece, next - at);
      other.process(std::span(pieces).subspan(at, count));
      at -= piece - count;
    }
    CHECK(pieces == whole);
  }
}
TEST_CASE("limiter: with half of the strength, the sound as it came is mixed in at the same time") {
  const auto in = tone(48000, 1000, 0.8, 5000);
  audio::chain half{audio::mono(48000), audio::gain(-6_dB), limiter{}};
  half.set_strength(0.5);
  auto out = in;
  half.process(out);
  const double by = 0.5 + 0.5 * std::pow(10, -6 / 20.);
  double off = 0;
  for (std::size_t i = 2000; i < in.size(); ++i)
    off = std::max(off,
                   std::fabs(static_cast<double>(out[i]) - by * static_cast<double>(in[i - 88])));
  CHECK(off < 1e-6);
  // At a strength of 0 it is the sound itself, and as late as with all of it.
  audio::chain none{audio::mono(48000), limiter{}};
  none.set_strength(0);
  auto dry = in;
  none.process(dry);
  CHECK(std::ranges::equal(std::span(dry).subspan(2000), std::span(in).subspan(1912, 3000)));
}
TEST_CASE("limiter: only a chain with a limiter is late, or has memory for it") {
  const audio::chain plain{audio::stereo(48000), audio::gain(0_dB)};
  CHECK_EQ(plain.delay(), std::size_t{0});
  CHECK(sizeof(plain) < 200);
  const audio::chain two{audio::stereo(48000), limiter{}, limiter{.ceiling = -6_dB}};
  CHECK_EQ(two.delay(), std::size_t{176});
  CHECK(sizeof(audio::chain<2, limiter>) < 12000);
}
TEST_CASE("limiter: broken samples are silence, and the largest are held") {
  constexpr float most = std::numeric_limits<float>::max();
  auto song = recording(48000, {0.5F, std::numeric_limits<float>::quiet_NaN(), most, -most, 0.5F});
  song.samples.resize(500, 0.25F);
  const auto done = audio::apply(song, limiter{});
  REQUIRE(done);
  CHECK_EQ(done->replaced, std::uint64_t{1});
  CHECK(signals::peak(song.samples) <= std::pow(10, -1 / 20.));
  CHECK(std::ranges::all_of(song.samples, [](float one) { return std::isfinite(one); }));
}
TEST_CASE("limiter: what it cannot do is refused in a sentence") {
  const auto says = [](double rate, limiter how, audio::error why) {
    auto song = recording(rate, {1, 2, 3});
    const auto done = audio::apply(song, how);
    CHECK(!done);
    CHECK(done || done.error().why == why);
    CHECK_EQ(song.samples[2], 3.0F);
    static std::array<char, 160> text;
    if (!done)
      text = done.error().text;
    return std::string_view(text.data());
  };
  CHECK_EQ(says(8000, {}, audio::error::rate),
           "the limiter needs 10000 to 192000 samples a second, and this sound has 8000");
  CHECK_EQ(says(192001, {}, audio::error::rate),
           "the limiter needs 10000 to 192000 samples a second, and this sound has 192001");
  for (const limiter how :
       {limiter{.ceiling = audio::decibels(121)},
        limiter{.ceiling = audio::decibels(std::numeric_limits<double>::quiet_NaN())},
        limiter{.release = audio::duration(-1)}, limiter{.release = audio::duration(61)}})
    CHECK_EQ(says(48000, how, audio::error::setting),
             "the limiter has a setting that is out of its range");
  audio::chain runs{audio::mono(48000), limiter{}};
  CHECK(runs.set(limiter{.release = audio::duration(61)}) ==
        std::unexpected(audio::error::setting));
}
