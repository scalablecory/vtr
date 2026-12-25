// The peak between the samples against the EBU's test signals 15 to 23 (Tech 3341, November
// 2023, table 1), and `meter`, which holds its memory, against `processor`.
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <vector>
#include <vtr/audio_meter/frame_peak.hpp>
#include <vtr/audio_meter/meter.hpp>
#include <vtr/audio_meter/true_peak.hpp>
#include <vtr/testing/testing.hpp>
using namespace vtr::audio_meter;

namespace {
constexpr double pi = std::numbers::pi;

// A sine of `part` of the sample rate, faded in and out in 480 samples, in both channels.
std::vector<float> sine(double part, double size, double degrees, std::size_t frames = 4800) {
  std::vector<float> made;
  for (std::size_t i = 0; i < frames; ++i) {
    const double x = static_cast<double>(i), left = static_cast<double>(frames - 1 - i);
    const double fade = std::min({1.0, x / 480, left / 480});
    const auto sample =
        static_cast<float>(size * fade * std::sin(2 * pi * part * x + degrees * pi / 180));
    made.insert(made.end(), {sample, sample});
  }
  return made;
}
double peak_of(double rate, std::span<const float> sound) {
  true_peak heard(stereo(rate));
  heard.process(sound);
  heard.finish();
  return heard.read().value;
}
bool right(double value, double wanted) { return value <= wanted + 0.2 && value >= wanted - 0.4; }

// The EBU's signals 20 to 23: at four times the rate, a sine of a sixth of it with one period
// of a quarter and twice the size in the middle, then a low-pass at half of the rate, and
// every fourth sample from `offset` on.
std::vector<float> burst(std::size_t offset) {
  constexpr std::size_t length = 4 * 2400, middle = 24 * 200; // whole periods of 24
  std::vector<double> fine(length);
  for (std::size_t i = 0; i < length; ++i) {
    const double x = static_cast<double>(i);
    const double fade = std::min({1.0, x / 1200, static_cast<double>(length - 1 - i) / 1200});
    if (i >= middle && i < middle + 16)
      fine[i] = std::sin(2 * pi * static_cast<double>(i - middle) / 16);
    else
      fine[i] = 0.5 * fade *
                std::sin(2 * pi * (i < middle ? x : static_cast<double>(i - middle - 16)) / 24);
  }
  std::vector<float> made;
  for (std::size_t at = offset; at < length; at += 4) {
    double sum = 0;
    for (int away = -256; away <= 256; ++away) {
      const auto from = static_cast<std::ptrdiff_t>(at) + away;
      if (from < 0 || from >= static_cast<std::ptrdiff_t>(length))
        continue;
      const double window =
          0.42 + 0.5 * std::cos(pi * away / 256) + 0.08 * std::cos(pi * away / 128);
      const double tap = away == 0 ? 0.25 : std::sin(pi * away / 4) / (pi * away);
      sum += fine[static_cast<std::size_t>(from)] * tap * window;
    }
    made.insert(made.end(), {static_cast<float>(sum), static_cast<float>(sum)});
  }
  return made;
}
float highest_sample(std::span<const float> sound) {
  float most = 0;
  for (const float sample : sound)
    most = std::max(most, std::fabs(sample));
  return most;
}
} // namespace

TEST_CASE("true peak: the EBU's signals 15 to 19 read what its table says, at every rate") {
  for (const double rate : {44100.0, 48000.0, 96000.0, 192000.0}) {
    CHECK(right(peak_of(rate, sine(1.0 / 4, 0.5, 0)), -6));
    CHECK(right(peak_of(rate, sine(1.0 / 4, 0.5, 45)), -6));
    CHECK(right(peak_of(rate, sine(1.0 / 6, 0.5, 60)), -6));
    CHECK(right(peak_of(rate, sine(1.0 / 8, 0.5, 67.5)), -6));
    CHECK(right(peak_of(rate, sine(1.0 / 4, 1.41, 45)), 3));
  }
  // The samples of the last one are 3 dB below its peak.
  CHECK(highest_sample(sine(1.0 / 4, 1.41, 45)) < 1);
}

TEST_CASE("true peak: the EBU's signals 20 to 23 read the same at each of four offsets") {
  for (const std::size_t offset : {0u, 1u, 2u, 3u})
    CHECK(right(peak_of(48000, burst(offset)), 0));
  CHECK(highest_sample(burst(2)) < 0.95f); // it is between the samples at one of them
}

TEST_CASE("true peak: a tone of any pitch up to 0.45 of the rate is off by 0.17 dB at most") {
  // At a quarter of the rate and 22.5 degrees no sample ever comes nearer to the peak, and no
  // place in the middle of two.
  for (const double part : {0.01, 0.1, 0.2499, 0.25, 0.3333, 0.4001, 0.4444, 0.45})
    for (const double degrees : {0.0, 22.5, 30.0, 77.0}) {
      const double read = peak_of(48000, sine(part, 1, degrees, 9600));
      CHECK(read <= 0.04 && read >= -0.17);
    }
}

TEST_CASE("true peak: each place between two samples has every pitch at its height") {
  std::size_t place = 0;
  for (const auto& taps : detail::peak_filter) {
    ++place;
    double sum = 0;
    for (const float tap : taps)
      sum += static_cast<double>(tap);
    CHECK(std::fabs(sum - 1) < 1e-6);
    for (const double part : {0.01, 0.1, 0.2, 0.3, 0.4, 0.45}) {
      // What the filter makes of a wave whose top is at the place itself.
      double along = 0, across = 0;
      for (std::size_t i = 0; i < taps.size(); ++i) {
        const double away = static_cast<double>(i) - 15 - static_cast<double>(place) / 8;
        along += static_cast<double>(taps[i]) * std::cos(2 * pi * part * away);
        across += static_cast<double>(taps[i]) * std::sin(2 * pi * part * away);
      }
      CHECK(std::fabs(20 * std::log10(along)) < 0.04);
      CHECK(std::fabs(across) < 0.01);
    }
  }
}

TEST_CASE("true peak: it is that of a program with each tap for each sample, to the bit") {
  std::uint32_t random = 1;
  for (const auto& [rate, stride] : {std::pair{48000.0, 1u}, {96000.0, 2u}, {192000.0, 4u}})
    for (int time = 0; time < 50; ++time) { // short sounds, each with its peak somewhere else
      constexpr std::size_t before = detail::peak_taps - 1, frames = 100;
      std::vector<float> noise(before + frames);
      for (std::size_t i = before; i < noise.size(); ++i) {
        random = random * 1664525 + 1013904223;
        noise[i] = static_cast<float>(random >> 8) / (1 << 23) - 1;
      }
      double highest = std::fabs(static_cast<double>(noise.back()));
      for (std::size_t i = 0; i < frames; ++i) {
        highest = std::max(highest, std::fabs(static_cast<double>(noise[i + before])));
        for (std::size_t place = stride; place < detail::peak_places; place += stride) {
          double sum = 0;
          for (std::size_t tap = 0; tap < detail::peak_taps; ++tap)
            sum += static_cast<double>(detail::peak_filter[place - 1][tap]) *
                   static_cast<double>(noise[i + tap]);
          highest = std::max(highest, std::fabs(sum));
        }
      }
      true_peak heard(mono(rate));
      heard.process(std::span(noise).subspan(before));
      CHECK_EQ(heard.read().value, decibels::of(highest).value);
    }
}

TEST_CASE("true peak: a constant is what it is, and no sample is above its own peak") {
  true_peak heard(mono(48000));
  const std::vector<float> constant(1000, 0.25f);
  heard.process(std::span(constant).first(500));
  heard.reset(); // forgets the step at the beginning, which rings
  std::vector<float> rise(2000);
  for (std::size_t i = 0; i < rise.size(); ++i)
    rise[i] = 0.25f * std::min(1.0f, static_cast<float>(i) / 1000);
  heard.process(rise);
  CHECK(std::fabs(heard.read().value - 20 * std::log10(0.25)) < 0.001);
  // One sample alone is its own highest place.
  true_peak alone(mono(48000));
  alone.process(std::array{0.5f});
  CHECK_EQ(alone.read().value, decibels::of(0.5).value);
}

TEST_CASE("true peak: each channel has its own, and the peak at the very end is found") {
  // Two samples of 1 at the end: the curve between them goes to 4 / pi, and more is not heard
  // until the sound has ended.
  std::vector<float> sound(2 * 100);
  sound[2 * 98] = sound[2 * 99] = 1;
  sound[2 * 50 + 1] = 0.1f;
  true_peak heard(stereo(48000));
  heard.process(sound);
  const auto before = heard.read(0).value;
  heard.finish();
  CHECK_EQ(before, 0.0);
  CHECK(std::fabs(heard.read(0).value - 20 * std::log10(4 / pi)) < 0.1);
  CHECK_EQ(heard.read(1).value, decibels::of(static_cast<double>(0.1f)).value);
  CHECK_EQ(heard.read().value, heard.read(0).value);
  // What follows begins in silence: nothing of the last sound is left between its samples.
  true_peak again(stereo(48000));
  again.process(sound);
  again.finish();
  const auto sum = again.read(0).value;
  again.process(std::array{1.0f, 0.0f});
  again.finish();
  CHECK_EQ(again.read(0).value, sum);
  again.reset();
  CHECK_EQ(again.read().value, -120.0);
}

TEST_CASE("true peak: the same sound in any pieces gives the same bits, and NaN is silence") {
  auto sound = sine(0.21, 0.7, 10);
  sound[1001] = std::numeric_limits<float>::quiet_NaN();
  sound[1002] = std::numeric_limits<float>::infinity();
  auto silent = sound;
  silent[1001] = silent[1002] = 0;
  true_peak whole(stereo(44100));
  CHECK_EQ(whole.process(silent), 0u);
  for (const std::size_t frames : {1u, 7u, 63u, 65u}) {
    true_peak pieces(stereo(44100));
    std::size_t replaced = 0;
    for (std::span<const float> left(sound); !left.empty();) {
      const auto piece = left.first(std::min(2 * frames, left.size()));
      replaced += pieces.process(piece);
      left = left.subspan(piece.size());
    }
    CHECK_EQ(replaced, 2u);
    CHECK_EQ(pieces.read(0).value, whole.read(0).value);
    CHECK_EQ(pieces.read(1).value, whole.read(1).value);
  }
}

TEST_CASE("frame peak: what true_peak finds, at the frame that it belongs to") {
  for (const double rate : {44100.0, 96000.0, 192000.0}) {
    auto sound = sine(0.21, 0.5, 10, 2000);
    sound[2 * 1000 + 1] = 0.9f; // the right channel, alone
    frame_peak peaks(stereo(rate));
    double highest = 0;
    std::size_t at = 0;
    for (std::size_t i = 0; i < 2000 + 32; ++i) {
      std::array<double, 2> frame{};
      if (i < 2000)
        frame = {static_cast<double>(sound[2 * i]), static_cast<double>(sound[2 * i + 1])};
      if (const double size = peaks.follow(frame); size > highest) {
        highest = size;
        at = i;
      }
    }
    CHECK(std::fabs(decibels::of(highest).value - peak_of(rate, sound)) < 1e-9);
    // Between this sample and one of its neighbours.
    CHECK(at == 1000 + frame_peak<2>::late || at == 999 + frame_peak<2>::late);

    // A click in silence is highest at its own sample: that frame, and no other.
    frame_peak click(stereo(rate));
    for (std::size_t i = 0; i < 100; ++i) {
      const double size = click.follow(std::array{i == 40 ? 0.9 : 0.0, 0.0});
      CHECK_EQ(size == 0.9, i == 40 + frame_peak<2>::late);
    }
  }
}

TEST_CASE("meter: it measures what processor does, and a NaN is silence and counted") {
  auto sound = sine(0.01, 1.2, 0);
  std::array<channel_state, 2> state;
  processor by_frame;
  REQUIRE(by_frame.bind(2, state));
  for (std::size_t i = 0; i < sound.size(); i += 2)
    REQUIRE(by_frame.process(std::span<const float>(sound).subspan(i, 2)));
  meter level(stereo(48000));
  level.process(std::span<const float>(sound).first(10));
  level.process(std::span<const float>(sound).subspan(10));
  for (const unsigned channel : {0u, 1u}) {
    const auto ours = level.read(channel);
    const auto theirs = by_frame.read(channel);
    REQUIRE(theirs);
    CHECK_EQ(ours.rms, theirs->rms);
    CHECK_EQ(ours.dc, theirs->dc);
    CHECK_EQ(ours.sample_peak, theirs->sample_peak);
    CHECK_EQ(ours.count, theirs->count);
    CHECK_EQ(ours.over_unity, theirs->over_unity);
    CHECK(ours.over_unity > 0);
    CHECK(std::fabs(ours.rms_db() - 20 * std::log10(ours.rms)) < 1e-12);
    CHECK(std::fabs(ours.peak_db() - 20 * std::log10(ours.sample_peak)) < 1e-12);
  }
  level.reset();
  CHECK_EQ(level.read(0).rms_db(), -120.0);
  constexpr float nan = std::numeric_limits<float>::quiet_NaN();
  CHECK_EQ(level.process(std::array{1.0f, nan, 1.0f, 0.5f}), 1u);
  CHECK_EQ(level.read(0).rms, 1.0);
  CHECK_EQ(level.read(0).peak_db(), 0.0);
  CHECK_EQ(level.read(0).over_unity, 0u);
  CHECK_EQ(level.read(1).dc, 0.25);
  CHECK((level.form() == form{48000, 2}));
}

TEST_CASE("meters: a form that cannot be measured is refused by name") {
  const auto refused = [](auto&& make, error why) {
    try {
      make();
    } catch (const vtr::invalid_argument& failure) {
      return failure.is(why);
    }
    return false;
  };
  constexpr double nan = std::numeric_limits<double>::quiet_NaN();
  for (const double rate : {0.0, nan, 2e7}) {
    CHECK(refused([&] { true_peak peak(stereo(rate)); }, error::invalid_rate));
    CHECK(refused([&] { meter level(stereo(rate)); }, error::invalid_rate));
  }
  CHECK(refused([] { true_peak peak(layout<2>{48000, 0}); }, error::invalid_channels));
  CHECK(refused([] { meter level(layout<2>{48000, 0}); }, error::invalid_channels));
  CHECK(refused([] { true_peak peak(layout<2>{48000, 3}); }, error::too_many_channels));
  CHECK(refused([] { meter level(layout<2>{48000, 3}); }, error::too_many_channels));
}
