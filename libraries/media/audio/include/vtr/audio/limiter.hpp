// A ceiling for a sound: the last effect before a loudspeaker or a file (decision 0247 items 24
// and 25).
//
//   chain out{stereo(48000), gain(9_dB), limiter{.ceiling = -1_dB}};
//
// It hears a peak 1.5 ms before it comes, and turns all channels down in time, on a straight
// line. So the peak keeps its form, where cutting it off would crackle. The sound comes out
// `chain::delay()` frames later for it, 1.5 ms and 16 frames; `apply` takes them away again.
//
// No sample is ever above the ceiling. The curve between the samples is held too: true peak as
// ITU-R BS.1770 counts it, to 0.01 dB, and 0.03 dB at 10000 samples a second. A meter that looks
// closer than the standard asks finds up to 0.06 dB for a sound that ends at 20 kHz, and up to 1.3
// dB for noise up to half of the rate. That is what the usual ceiling of -1 dB has room for.
//
// Put it at the end: what is made louder behind it is over the ceiling again. With a strength
// below 1 (`chain::set_strength`) it promises nothing, since the sound as it came is mixed in.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vtr/audio/chain.hpp>
#include <vtr/audio/detail/running.hpp>
#include <vtr/audio/error.hpp>
#include <vtr/audio_meter/frame_peak.hpp>
#include <vtr/audio_sample/units.hpp>
#include <vtr/signal_envelope/ahead.hpp>

namespace vtr::audio {
namespace detail {
template <unsigned Room>
class running_limiter;
}

// For 10000 to 192000 samples a second.
struct limiter {
  decibels ceiling{-1};  // within 120 dB of 0, full scale
  duration release{0.1}; // the time to 63 % of the way back, from 10 ms after the last peak on;
                         // a minute at most

  friend constexpr bool operator==(const limiter&, const limiter&) = default;
  static constexpr bool holds_peaks = true; // for `chain`: what goes over in front of it may
  [[nodiscard]] static constexpr const char* name() noexcept { return "limiter"; }
  [[nodiscard]] static constexpr const char* rates() noexcept { return "10000 to 192000"; }
  template <unsigned Room>
  using running = detail::running_limiter<Room>; // for `chain` only
};

namespace detail {
template <unsigned Room>
class running_limiter {
  using peaks = audio_meter::frame_peak<Room>;
  using gains = signal_envelope::ahead<288>;

public:
  static constexpr std::size_t most_delay = peaks::late + 288; // frames
  [[nodiscard]] std::size_t delay() const noexcept { return delay_; }

  std::expected<void, error> start(const limiter& how, double rate, unsigned channels) noexcept {
    if (!(rate >= 10000 && rate <= 192000))
      return std::unexpected(error::rate);
    if (!good(how))
      return std::unexpected(error::setting);
    asked_ = how;
    rate_ = rate;
    channels_ = channels;
    peaks_ = peaks(layout<Room>{rate, channels});
    gains_ = gains(
        rate,
        {.ahead_seconds = 0.0015, .hold_seconds = 0.01, .release_seconds = how.release.seconds});
    delay_ = static_cast<std::uint32_t>(peaks::late + gains_.frames());
    ceiling_ = glide(factor(how));
    highest_ = factor(how);
    return {};
  }
  std::expected<void, error> change(const limiter& how) noexcept {
    if (how == asked_)
      return {};
    if (!good(how))
      return std::unexpected(error::setting);
    asked_ = how;
    gains_.set_release(rate_, how.release.seconds);
    ceiling_.aim(factor(how), glide_frames(rate_));
    // What was heard under the old ceiling still comes out under that one.
    highest_ = std::max(highest_, factor(how));
    until_ = glide_frames(rate_) + delay_;
    return {};
  }
  void process(std::span<double> frames) noexcept {
    for (; !frames.empty(); frames = frames.subspan(channels_)) {
      const auto frame = frames.first(channels_);
      const double peak = peaks_.follow(frame), most = ceiling_.next();
      const double by = gains_.follow(peak > most ? most / peak : 1);
      if (until_ > 0 && --until_ == 0)
        highest_ = ceiling_.now();
      double* const waits = &waits_[at_ * channels_];
      for (unsigned channel = 0; channel < channels_; ++channel) {
        const double sample = std::clamp(by * waits[channel], -highest_, highest_);
        waits[channel] = frame[channel];
        frame[channel] = sample;
      }
      at_ = at_ + 1 == delay_ ? 0 : at_ + 1;
    }
  }
  void settle() noexcept {}

private:
  static bool good(const limiter& how) noexcept {
    return fmath::fabs(how.ceiling.value) <= 120 && how.release.seconds >= 0 &&
           how.release.seconds <= 60;
  }
  // The largest `float` that is not above the ceiling, since a sample is one in the end.
  static double factor(const limiter& how) noexcept {
    const double exact = how.ceiling.factor();
    const auto near = static_cast<float>(exact);
    return static_cast<double>(static_cast<double>(near) > exact ? near * (1 - 0x1p-24F) : near);
  }

  limiter asked_{}; // the last setting that was taken
  double rate_ = 48000;
  peaks peaks_;
  gains gains_;
  glide ceiling_{1};                 // for what is heard now
  double highest_ = 1;               // for what comes out: the largest of the ceilings
  std::uint32_t until_ = 0;          // that it was heard under in these frames
  std::uint32_t delay_ = 1, at_ = 0; // frames that wait, and the oldest of them
  unsigned channels_ = 1;
  std::array<double, most_delay * Room> waits_{}; // the sound of the last `delay_` frames
};
} // namespace detail
} // namespace vtr::audio
