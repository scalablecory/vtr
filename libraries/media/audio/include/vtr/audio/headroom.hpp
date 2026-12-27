// Room for an effect that makes a sound louder, taken only as the sound needs it (decision
// 0264):
//
//   chain warm{stereo(48000), low_shelf(200_Hz, 9_dB), headroom{}, limiter{}};
//
// What comes in may be over full scale. It begins `begins` softer, and when a peak would still
// go over, all of the sound sinks by `a_second` until that peak fits. It never gets louder
// again while something plays, so nothing pumps. After two seconds of a pause (no sample over
// -60 dB) it begins anew.
//
// Until it is down, the first loud peaks go on over full scale: put a `limiter` behind it, or
// play into something that limits. It counts the samples, not the curve between them.
//
// It is never more than 24 dB down, so that a burst of rubbish does not leave the rest of a song
// inaudible. What needs more than that stays over full scale, and is the limiter's work for as
// long as it lasts.
//
// It adds no delay. The same setting again changes nothing, whatever happens to the effects in
// front of it. Another one begins anew, within 0.2 s. With both numbers 0 no bit is changed.
#pragma once
#include <algorithm>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vtr/audio/chain.hpp>
#include <vtr/audio/detail/running.hpp>
#include <vtr/audio/error.hpp>
#include <vtr/audio_sample/units.hpp>
#include <vtr/fmath/fmath.hpp>

namespace vtr::audio {
namespace detail {
class running_headroom;
}

// A level for all of the sound, which goes down when a peak needs it, and up only in a pause.
struct headroom {
  decibels begins{3};   // softer than it came; from 0 to 24 dB
  decibels a_second{1}; // how fast it sinks when it must; from 0, never, to 120 dB

  friend constexpr bool operator==(const headroom&, const headroom&) = default;
  [[nodiscard]] static constexpr const char* name() noexcept { return "headroom"; }
  template <unsigned Room>
  using running = detail::running_headroom; // for `chain` only
};

namespace detail {
class running_headroom {
  static constexpr double most_down = 24;       // decibels
  static constexpr double silent = 1e-3;        // -60 dB
  static constexpr double pause_seconds = 2;    // that are silent
  static constexpr double begins_seconds = 0.2; // from where it is to a new setting

public:
  std::expected<void, error> start(const headroom& how, double rate, unsigned channels) noexcept {
    if (!good(how))
      return std::unexpected(error::setting);
    asked_ = how;
    rate_ = rate;
    channels_ = channels;
    begin();
    factor_ = glide(how_loud());
    return {};
  }
  std::expected<void, error> change(const headroom& how) noexcept {
    if (how == asked_)
      return {};
    if (!good(how))
      return std::unexpected(error::setting);
    asked_ = how;
    begin();
    factor_.aim(how_loud(), static_cast<std::uint32_t>(std::max(1.0, rate_ * begins_seconds)));
    return {};
  }
  void process(std::span<double> frames) noexcept {
    for (const double sample : frames)
      peak_ = std::max(peak_, fmath::fabs(sample));
    for (; !frames.empty() && factor_.moving(); frames = frames.subspan(channels_)) {
      const double by = factor_.next();
      for (double& sample : frames.first(channels_))
        sample *= by;
    }
    const double by = factor_.now();
    for (double& sample : frames)
      sample *= by;
  }
  void settle() noexcept {
    const double peak = std::exchange(peak_, 0);
    quiet_ = peak > silent ? 0 : quiet_ + piece_frames;
    if (quiet_ >= pause_seconds * rate_) {
      quiet_ = 0;
      begin();
      factor_ = glide(how_loud()); // at once, so that the next sound hears nothing of it
      return;
    }
    if (peak > highest_) {
      highest_ = peak;
      needed_ = std::min(decibels::of(peak).value, most_down);
    }
    if (needed_ > down_ && !factor_.moving()) {
      down_ = std::min(needed_, down_ + asked_.a_second.value * piece_frames / rate_);
      factor_.aim(how_loud(), piece_frames);
    }
  }

private:
  static bool good(const headroom& how) noexcept { // not for a NaN
    return how.begins.value >= 0 && how.begins.value <= most_down && how.a_second.value >= 0 &&
           how.a_second.value <= 120;
  }
  void begin() noexcept {
    down_ = asked_.begins.value;
    highest_ = 1;
    needed_ = 0;
  }
  [[nodiscard]] double how_loud() const noexcept { return decibels(-down_).factor(); }

  headroom asked_{}; // the last setting that was taken
  double rate_ = 1;
  double down_ = 3;                 // decibels, where the level is or is just going
  double highest_ = 1, needed_ = 0; // the loudest sample since it began, and the same in decibels
  double peak_ = 0;                 // of the frames since the last `settle`
  double quiet_ = 0;                // frames since a sample was over -60 dB
  glide factor_{1};
  unsigned channels_ = 1;
};
} // namespace detail
} // namespace vtr::audio
