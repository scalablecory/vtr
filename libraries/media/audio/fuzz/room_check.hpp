// What `with_room` promises of each way, checked on the samples and not on what it says of itself:
// while something plays and no knob is turned, no sample comes out louder than one before it did,
// and none softer than it came in. For the fuzz target and for tests/audio_room_test.cpp.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <expected>
#include <span>
#include <vtr/audio/room.hpp>

namespace room_check {
namespace audio = vtr::audio;

// An effect that makes every pitch as much louder, so that each sample shows the gain.
struct flat {
  audio::decibels by; // 0 to 60

  friend constexpr bool operator==(const flat&, const flat&) = default;
  static constexpr const char* name() noexcept { return "flat"; }
  template <unsigned Room>
  class running {
  public:
    std::expected<void, audio::error> start(const flat& how, double, unsigned) noexcept {
      return change(how);
    }
    std::expected<void, audio::error> change(const flat& how) noexcept {
      if (!(how.by.value >= 0 && how.by.value <= 60))
        return std::unexpected(audio::error::setting);
      factor_ = how.by.factor();
      return {};
    }
    void process(std::span<double> frames) noexcept {
      for (double& sample : frames)
        sample *= factor_;
    }
    void settle() noexcept {}

  private:
    double factor_ = 1;
  };
};
inline audio::decibels room(const flat& how) noexcept { return how.by; }
inline flat with_less(flat how, audio::decibels less) noexcept {
  return {audio::decibels(std::max(0.0, how.by.value - less.value))};
}

// Compares what goes into a chain of one `flat` with what comes out.
class watcher {
public:
  explicit watcher(double rate) : rate_(rate) {}
  // A knob was turned, or another way chosen: the level may move for a while.
  void turned() noexcept { free_ = static_cast<std::size_t>(rate_) + 128; }
  // False where the promise is broken. `before` and `after` are mono.
  bool holds(std::span<const float> before, std::span<const float> after) noexcept {
    for (std::size_t i = 0; i < before.size(); ++i) {
      const double in = std::fabs(static_cast<double>(before[i]));
      const double out = std::fabs(static_cast<double>(after[i]));
      const bool in_pause = quiet_ >= 2 * rate_ - 128; // a pause counts whole pieces
      quiet_ = in < 1e-3 ? quiet_ + 1 : 0;
      if (in_pause)
        free_ = std::max<std::size_t>(free_, 128);
      if (in < 1e-20) // as good as nothing, and no gain can be read from it
        continue;
      const double gain = out / in;
      if (free_ > 0) {
        --free_;
        gain_ = gain;
        continue;
      }
      if (gain > gain_ * (1 + 1e-6) || gain < 1 - 1e-6)
        return false;
      gain_ = gain;
    }
    return true;
  }

private:
  double rate_;
  double gain_ = 1e9;    // of the last sample that showed one
  double quiet_ = 0;     // frames below -60 dB, up to now
  std::size_t free_ = 0; // frames for which the level may move
};
} // namespace room_check
