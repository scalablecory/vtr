// When the requests of a set rate are due. The moments are drawn from a seed and do not depend on
// what the server does: people do not wait for each other before they click. The gaps are
// exponential (a Poisson process), so a second has now more and now fewer than the rate, and the
// schedules of several threads together are one of the summed rate.
#pragma once

#include <cmath>
#include <cstdint>
#include <vtr/core/panic.hpp>
#include <vtr/time/time.hpp>

namespace load {

class schedule {
public:
  // `rate` a second, more than 0, from `start` on. The same seed gives the same moments.
  schedule(double rate, vtr::time::instant start, std::uint64_t seed)
      : mean_ns_(1e9 / rate), at_(start), state_(seed) {
    VTR_ASSERT(rate > 0);
    advance();
  }
  // The next moment that has not been taken.
  [[nodiscard]] vtr::time::instant next() const noexcept { return at_; }
  vtr::time::instant take() noexcept {
    const vtr::time::instant due = at_;
    advance();
    return due;
  }

private:
  void advance() noexcept {
    // SplitMix64, whose top 53 bits give a number in (0, 1].
    std::uint64_t z = state_ += 0x9E3779B97F4A7C15U;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9U;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBU;
    z ^= z >> 31;
    const double chance = static_cast<double>((z >> 11) + 1) * 0x1p-53;
    // The part of a nanosecond that is left over goes to the next gap, so a high rate is held too.
    const double gap = left_over_ - std::log(chance) * mean_ns_;
    const double whole = std::floor(gap);
    left_over_ = gap - whole;
    at_ += vtr::time::nanoseconds(static_cast<std::int64_t>(whole));
  }

  double mean_ns_;
  double left_over_ = 0;
  vtr::time::instant at_;
  std::uint64_t state_;
};

} // namespace load
