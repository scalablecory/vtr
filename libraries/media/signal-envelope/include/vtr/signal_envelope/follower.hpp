// How loud a signal is just now: a needle that goes up fast and comes down slowly (decision
// 0247 item 10).
//
//   follower needle(48000, {.rise_seconds = 0.3, .fall_seconds = 0.3});
//   needle.follow(block, 2);  // stereo: the louder channel counts
//   needle.level_db();
//
// A call allocates nothing, throws nothing and does the same work for each sample. A
// sample that is no number is taken for silence, and counted.
#pragma once
#include <algorithm>
#include <cstdint>
#include <span>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/signal_envelope/envelope.hpp>

namespace vtr::signal_envelope {
// The error domain of `error`, for what `follower`'s constructor throws.
inline constexpr error_domain envelope_error_domain{
    "signal-envelope",
    [](std::uint16_t detail) noexcept { return describe(static_cast<error>(detail)); }};
constexpr const error_domain& domain_of(error) noexcept { return envelope_error_domain; }
constexpr errc to_errc(error) noexcept { return errc::invalid_argument; }

// How long the needle takes to 63 % of the way, up and down; 0 is at once. A peak stays
// for `hold_seconds` before it falls.
struct times {
  double rise_seconds = 0.01, fall_seconds = 0.1, hold_seconds = 0;
};

// Follows the size of a signal (the absolute value of its samples, not their power).
class follower {
public:
  // Throws: `invalid_argument` for a rate that is not above 0, a time that is negative or
  // no number, one so long that the needle would never move (`unrepresentable`), and a
  // hold of more than 2^52 samples.
  follower(double rate, times how)
      : rise_(step(rate, how.rise_seconds)), fall_(step(rate, how.fall_seconds)),
        hold_(how.hold_seconds * rate) {
    if (!(hold_ >= 0 && hold_ <= 0x1p52))
      raise<invalid_argument>(error::invalid_parameter);
  }

  // One more sample. Returns the level after it.
  double follow(double sample) noexcept {
    double size = fmath::fabs(sample);
    if (!fmath::isfinite(size)) {
      size = 0;
      ++replaced_;
    }
    if (size >= level_) {
      level_ += rise_ * (size - level_);
      held_ = 0;
    } else if (held_ < hold_) {
      ++held_;
    } else {
      level_ += fall_ * (size - level_);
      if (level_ < 1e-60) // before the numbers that a processor is slow with
        level_ = 0;
    }
    return level_;
  }
  // A block of several channels that lie side by side. The loudest one counts, in every
  // frame. The block must end with a frame.
  void follow(std::span<const float> block, unsigned channels) noexcept {
    VTR_ASSERT(channels > 0 && block.size() % channels == 0);
    for (; !block.empty(); block = block.subspan(channels)) {
      double loudest = 0;
      for (const float sample : block.first(channels)) {
        const double size = fmath::fabs(static_cast<double>(sample));
        if (fmath::isfinite(size))
          loudest = std::max(loudest, size);
        else
          ++replaced_;
      }
      follow(loudest);
    }
  }

  // The level now, as the size of a sample: 1 is full scale.
  [[nodiscard]] double level() const noexcept { return level_; }
  // The same in decibels, and never less than `floor`: silence has none.
  [[nodiscard]] double level_db(double floor = -120) const noexcept {
    return level_ > 0 ? std::max(floor, fmath::log(level_) * 8.685889638065036553) : floor;
  }
  // Samples so far that were no numbers.
  [[nodiscard]] std::uint64_t replaced() const noexcept { return replaced_; }
  // Back to silence. The count stays.
  void reset() noexcept { level_ = held_ = 0; }

private:
  static double step(double rate, double seconds) {
    if (seconds == 0 && fmath::isfinite(rate) && rate > 0)
      return 1;
    const auto made = smoothing::prepare(rate, seconds);
    if (!made)
      raise<invalid_argument>(made.error());
    return made->step();
  }

  double rise_, fall_; // the part of the way for each sample
  double hold_;        // samples that a peak stays
  double level_ = 0;   // where the needle is
  double held_ = 0;    // samples since the last one that was as loud
  std::uint64_t replaced_ = 0;
};
} // namespace vtr::signal_envelope
