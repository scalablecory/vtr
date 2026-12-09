// Change detection.
//
//   cusum   Page's two-sided tabular CUSUM on a standardized stream z (z = residual /
//           its standard deviation): S+ = max(0, S+ + z - k), S- = max(0, S- - z - k);
//           an alarm when either exceeds h. With k = delta/2 it is the fastest detector
//           of a mean shift of delta standard deviations for a given false alarm rate
//           (Lorden 1971); h = 4 to 5 with k = 0.5 gives an in-control average run length
//           of several hundred samples. It detects small persistent shifts (a frequency
//           step, a slowly biased source) that a per-sample outlier test never flags.
//           On an alarm it reports the direction, the estimated onset (the last sample at
//           which that side's statistic was zero) and the shift estimate k + S / samples.
#pragma once

#include <cstdint>

namespace vtr::robust {

class cusum {
public:
  struct alarm {
    int direction = 0;       // +1 upward shift, -1 downward, 0 none
    std::uint64_t onset = 0; // sample index where the shift is estimated to begin
    double shift = 0.0;      // estimated shift, in standard deviations
  };

  constexpr cusum(double k, double h) noexcept : k_(k), h_(h) {}

  // Feeds the standardized value of sample `index`; returns the alarm if one fires (the
  // statistics then restart from zero).
  constexpr alarm add(double z, std::uint64_t index) noexcept {
    hi_ += z - k_;
    if (hi_ <= 0.0) {
      hi_ = 0.0;
      hi_start_ = index + 1;
    }
    lo_ += -z - k_;
    if (lo_ <= 0.0) {
      lo_ = 0.0;
      lo_start_ = index + 1;
    }
    alarm a;
    if (hi_ > h_) {
      const double n = static_cast<double>(index + 1 - hi_start_);
      a = {+1, hi_start_, k_ + hi_ / (n > 0 ? n : 1.0)};
    } else if (lo_ > h_) {
      const double n = static_cast<double>(index + 1 - lo_start_);
      a = {-1, lo_start_, -(k_ + lo_ / (n > 0 ? n : 1.0))};
    }
    if (a.direction != 0)
      reset(index + 1);
    return a;
  }

  constexpr void reset(std::uint64_t next_index) noexcept {
    hi_ = lo_ = 0.0;
    hi_start_ = lo_start_ = next_index;
  }
  [[nodiscard]] constexpr double upper() const noexcept { return hi_; }
  [[nodiscard]] constexpr double lower() const noexcept { return lo_; }

private:
  double k_, h_;
  double hi_ = 0.0, lo_ = 0.0;
  std::uint64_t hi_start_ = 0, lo_start_ = 0;
};

} // namespace vtr::robust
