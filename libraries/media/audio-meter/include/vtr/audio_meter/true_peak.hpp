// How high a sound goes between its samples, as ITU-R BS.1770-6 (December 2026), Annex 2,
// looks for it. A converter draws the curve through the samples, and that can go 3 dB and
// more over the highest of them: a file whose samples are all below full scale can clip in
// a loudspeaker.
//
//   true_peak peak(stereo(48000));
//   peak.process(block);
//   peak.read().value    // in decibels, 0 is full scale
//
// The curve is computed at 192 kHz and more: at 8 places for each sample up to 48 kHz, at 4
// up to 96 kHz and at 2 above. 32 samples around each place are used, so a peak between two
// samples is seen 16 samples late.
//
// All memory is inside, and a block costs a fixed amount for each frame. For the audio
// thread: nothing allocates, locks or throws after the constructor.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <vtr/audio_meter/error.hpp>
#include <vtr/audio_sample/layout.hpp>
#include <vtr/audio_sample/units.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/fmath/fmath.hpp>

namespace vtr::audio_meter {
using audio_sample::decibels, audio_sample::form, audio_sample::layout;
using audio_sample::mono, audio_sample::stereo;

namespace detail {
inline constexpr std::size_t peak_taps = 32, peak_places = 8;

// The Bessel function I0, which a Kaiser window is made of.
constexpr double bessel_i0(double x) noexcept {
  double sum = 1, term = 1;
  for (int k = 1; term > 1e-17 * sum; ++k) {
    term *= (x / 2 / k) * (x / 2 / k);
    sum += term;
  }
  return sum;
}
// For each place between two samples, an eighth of the way to seven, what the 32 samples
// around it count: a sinc under a Kaiser window of beta 5, which is flat to 0.04 dB up to
// 0.45 of the rate. Each adds up to 1, so that a constant reads as what it is.
inline constexpr auto peak_filter = [] {
  std::array<std::array<float, peak_taps>, peak_places - 1> made{};
  constexpr double beta = 5, half = peak_taps / 2;
  for (std::size_t place = 1; place < peak_places; ++place) {
    std::array<double, peak_taps> taps{};
    double sum = 0;
    for (std::size_t i = 0; i < peak_taps; ++i) {
      const double x = static_cast<double>(i) - (half - 1) -
                       static_cast<double>(place) / static_cast<double>(peak_places);
      const double part = x / half;
      taps[i] = fmath::sin(fmath::pi * x) / (fmath::pi * x) *
                bessel_i0(beta * fmath::sqrt(1 - part * part));
      sum += taps[i];
    }
    for (std::size_t i = 0; i < peak_taps; ++i)
      made[place - 1][i] = static_cast<float>(taps[i] / sum);
  }
  return made;
}();
// Of the eight places, how many to the next one that a sound of this rate needs.
constexpr std::size_t peak_stride(double rate) noexcept {
  return rate <= 48000 ? 1 : rate <= 96000 ? 2 : 4;
}
} // namespace detail

// The highest place of each channel so far.
template <unsigned Room>
class true_peak {
  static_assert(Room > 0, "a peak needs room for a channel");

public:
  // Throws: `invalid_argument` with `invalid_rate` for a rate that is not from 1 to
  // 10,000,000, `invalid_channels` for no channels, or `too_many_channels` for more than
  // there is room for.
  explicit true_peak(layout<Room> like) : rate_(like.rate), channels_(like.channels) {
    if (!(like.rate >= 1 && like.rate <= 1e7))
      raise<invalid_argument>(error::invalid_rate);
    if (like.channels == 0)
      raise<invalid_argument>(error::invalid_channels);
    if (like.channels > Room)
      raise<invalid_argument>(error::too_many_channels);
    stride_ = detail::peak_stride(like.rate);
  }

  // Hears a block and returns how many of its samples were no numbers, and silence here.
  // `block` is whole frames, the channels side by side: anything else is a mistake of the
  // program, and panics.
  std::size_t process(std::span<const float> block) noexcept {
    VTR_ASSERT(block.size() % channels_ == 0);
    std::size_t replaced = 0;
    while (!block.empty()) {
      const std::size_t frames = std::min(piece_frames, block.size() / channels_);
      for (unsigned channel = 0; channel < channels_; ++channel)
        replaced += hear(block.first(frames * channels_), channel);
      block = block.subspan(frames * channels_);
    }
    return replaced;
  }
  // Ends the sound: hears the silence after it, for a peak between its last samples. What
  // comes next is a new sound, whose peaks count on.
  void finish() noexcept {
    // More than the samples that are remembered, so what comes next begins after silence.
    const std::array<float, detail::peak_taps> silence{};
    for (unsigned channel = 0; channel < channels_; ++channel)
      (void)hear(silence, channel, 1);
  }

  // The highest peak of all channels, or of one, the first being 0. Never below -120 dB,
  // which is what silence reads.
  [[nodiscard]] decibels read() const noexcept {
    double highest = 0;
    for (const auto& one : channel_)
      highest = std::max(highest, one.peak);
    return level(highest);
  }
  [[nodiscard]] decibels read(unsigned channel) const noexcept {
    VTR_ASSERT(channel < channels_);
    return level(channel_[channel].peak);
  }
  // Forgets what was heard.
  void reset() noexcept { channel_.fill({}); }
  [[nodiscard]] audio_sample::form form() const noexcept { return {rate_, channels_}; }

private:
  static constexpr std::size_t piece_frames = 64, before = detail::peak_taps - 1;
  // The last 31 samples and a piece after them, and the largest size there was.
  struct channel_state {
    std::array<float, before + piece_frames> samples{};
    double peak = 0;
  };

  std::size_t hear(std::span<const float> piece, unsigned channel) noexcept {
    return hear(piece.subspan(channel), channel, channels_);
  }
  // Every `apart`th sample of the piece, the first included.
  std::size_t hear(std::span<const float> piece, unsigned channel, std::size_t apart) noexcept {
    auto& [samples, peak] = channel_[channel];
    const std::size_t count = (piece.size() + apart - 1) / apart;
    std::size_t replaced = 0;
    double highest = peak;
    for (std::size_t i = 0; i < count; ++i) {
      const double sample = static_cast<double>(piece[i * apart]);
      const bool good = fmath::isfinite(sample);
      replaced += good ? 0 : 1;
      samples[before + i] = good ? piece[i * apart] : 0;
      highest = good ? std::max(highest, fmath::fabs(sample)) : highest;
    }
    std::array<double, before + piece_frames> wide; // NOLINT: written before it is read
    for (std::size_t i = 0; i < before + count; ++i)
      wide[i] = static_cast<double>(samples[i]);
    for (std::size_t place = stride_; place < detail::peak_places; place += stride_) {
      // Tap by tap over the piece, and not sample by sample: each sample's sum has the same
      // terms in the same order, and the compiler can work on several samples at once. Four
      // taps for each turn, so that the sums are not stored and loaded for each.
      const auto& taps = detail::peak_filter[place - 1];
      std::array<double, piece_frames> sums{};
      for (std::size_t tap = 0; tap < detail::peak_taps; tap += 4) {
        const double one = static_cast<double>(taps[tap]), two = static_cast<double>(taps[tap + 1]),
                     three = static_cast<double>(taps[tap + 2]),
                     four = static_cast<double>(taps[tap + 3]);
        const double* const from = wide.data() + tap;
        for (std::size_t i = 0; i < count; ++i)
          sums[i] = sums[i] + one * from[i] + two * from[i + 1] + three * from[i + 2] +
                    four * from[i + 3];
      }
      for (std::size_t i = 0; i < count; ++i)
        highest = std::max(highest, fmath::fabs(sums[i]));
    }
    peak = highest;
    for (std::size_t i = 0; i < before; ++i)
      samples[i] = samples[count + i];
    return replaced;
  }
  static decibels level(double size) noexcept {
    return std::max(decibels(-120), decibels::of(size));
  }

  std::array<channel_state, Room> channel_{};
  double rate_;
  unsigned channels_;
  std::size_t stride_ = 1; // of the eight places, how many to the next
};
} // namespace vtr::audio_meter
