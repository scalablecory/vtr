// A gain that is down in time: for a limiter, and for whatever has to be quiet before
// something loud arrives (decision 0247 item 26).
//
//   ahead<> gain(48000, {});                    // looks 1.5 ms ahead
//   const double now = gain.follow(0.5 / peak); // the most that this frame may have
//   out = now * sound_from(gain.frames() ago);  // the sound waits, so that the gain is there
//
// For each frame it is told the largest gain that the frame may have, from 0 to 1, and gives a
// gain for the frame that came `frames()` before. That is never above what this one may have.
// It goes down in a straight line, stays there for a moment, so that it does not follow the
// waves of a bass, and comes back slowly.
//
// A call does a fixed amount of work, allocates nothing and throws nothing. The mean is a sum
// of whole numbers, so nothing drifts, and where every frame may have 1 the gain is exactly 1.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <vtr/core/failure.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/signal_envelope/follower.hpp>

namespace vtr::signal_envelope {
// How long before a loud frame the gain begins to go down, how long at least it stays there,
// and how long it then takes for 63 % of the way back; 0 is at once.
struct ahead_times {
  double ahead_seconds = 0.0015, hold_seconds = 0.01, release_seconds = 0.1;
};

// Room for looking `MostFrames` ahead: 288 are 1.5 ms at 192000 frames a second.
template <std::size_t MostFrames = 288>
class ahead {
public:
  // Why it cannot be had: a rate or a time that is negative or no number, or more frames to
  // look ahead than there is room for (`invalid_parameter`); a hold of more than 2^30 frames, or
  // a release so long that the gain would never move (`unrepresentable`).
  [[nodiscard]] static std::optional<error> refused(double rate, ahead_times how) noexcept {
    if (!(rate > 0 && fmath::isfinite(rate) && how.ahead_seconds >= 0 && how.hold_seconds >= 0 &&
          how.release_seconds >= 0 &&
          how.ahead_seconds * rate < static_cast<double>(MostFrames) + 0.5))
      return error::invalid_parameter;
    if (!(how.hold_seconds * rate <= 0x1p30) || !(step(rate, how.release_seconds) > 0x1p-40))
      return error::unrepresentable;
    return std::nullopt;
  }

  // Looks nowhere: gives back what it is told. For an object that gets its settings later.
  ahead() noexcept { ring_.fill(one); }
  // Throws: `invalid_argument` with the error of `refused`.
  ahead(double rate, ahead_times how) : ahead() {
    if (const auto no = refused(rate, how))
      raise<invalid_argument>(*no);
    count_ = static_cast<std::uint32_t>(how.ahead_seconds * rate + 0.5) + 1;
    sum_ = std::uint64_t{one} * count_;
    // Three spans that are over and one that goes on have at least the hold, the frames ahead
    // and one more in them.
    const auto hold = static_cast<std::uint32_t>(how.hold_seconds * rate + 0.5);
    span_ = (hold + count_) / 3 + 1;
    set_release(rate, how.release_seconds);
  }

  // Changes the time of the way back, while it runs. What `refused` would refuse is ignored.
  void set_release(double rate, double seconds) noexcept {
    if (const double part = step(rate, seconds); part > 0x1p-40)
      release_ = part;
  }

  // One more frame, which may have a gain of `most` and no larger one. What is no number, or
  // above 1, is 1. Returns the gain for the frame `frames()` ago.
  double follow(double most) noexcept {
    now_ = std::min(now_, most <= 1 ? std::max(most, 0.0) : 1.0);
    const double least = std::min(now_, earlier_);
    if (++in_span_ == span_) {
      in_span_ = 0;
      spans_ = {spans_[1], spans_[2], now_};
      earlier_ = std::min({spans_[0], spans_[1], spans_[2]});
      now_ = 1;
    }
    // At once down, and up by a part of the way; the last billionth is one step.
    held_ = least - held_ < 1e-9 ? least : held_ + release_ * (least - held_);
    // The mean over the frames ahead makes a straight line of a jump. Rounded down, so that it
    // is never above what it is made of.
    const auto next = static_cast<std::uint32_t>(held_ * one);
    sum_ += next;
    sum_ -= ring_[at_];
    ring_[at_] = next;
    at_ = at_ + 1 == count_ ? 0 : at_ + 1;
    return static_cast<double>(sum_) / (static_cast<double>(one) * count_);
  }
  // How many frames the sound has to wait for its gain.
  [[nodiscard]] std::size_t frames() const noexcept { return count_ - 1; }

private:
  static constexpr std::uint32_t one = std::uint32_t{1} << 30;
  // The part of the way for each frame: 0 for a time that cannot be.
  static double step(double rate, double seconds) noexcept {
    return seconds == 0 ? 1 : seconds > 0 ? -fmath::expm1(-1 / (seconds * rate)) : 0;
  }

  std::uint64_t sum_ = one; // of the last `count_` in the ring
  std::uint32_t count_ = 1; // the frames ahead and this one
  std::uint32_t span_ = 1, in_span_ = 0;
  std::uint32_t at_ = 0;          // the oldest in the ring
  double release_ = 1, held_ = 1; // the gain before the mean
  // The least of this span so far, of each of the last three, and of those three together.
  double now_ = 1, earlier_ = 1;
  std::array<double, 3> spans_{1, 1, 1};
  std::array<std::uint32_t, MostFrames + 1> ring_;
};
} // namespace vtr::signal_envelope
