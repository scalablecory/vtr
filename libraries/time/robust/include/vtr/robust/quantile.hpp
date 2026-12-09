// The P-squared algorithm (Jain and Chlamtac, CACM 28(10), 1985): one quantile of a
// stream in constant memory (five markers), without storing the samples. Approximate:
// the markers follow a piecewise-parabolic fit of the CDF; accuracy improves with the
// count and the smoothness of the distribution (tested against exact quantiles).
#pragma once

#include <cstdint>

namespace vtr::robust {

class p2_quantile {
public:
  // p in (0, 1), for example 0.5 for the median or 0.95.
  constexpr explicit p2_quantile(double p) noexcept : p_(p), dn_{0.0, p / 2, p, (1 + p) / 2, 1.0} {}

  constexpr void add(double x) noexcept {
    if (count_ < 5) {
      // Insertion sort of the first five.
      std::uint64_t i = count_++;
      q_[i] = x;
      while (i > 0 && q_[i - 1] > q_[i]) {
        const double t = q_[i - 1];
        q_[i - 1] = q_[i];
        q_[i] = t;
        --i;
      }
      if (count_ == 5)
        for (int k = 0; k < 5; ++k) {
          n_[k] = k;
          np_[k] = 4.0 * dn_[k];
        }
      return;
    }
    ++count_;
    int k;
    if (x < q_[0]) {
      q_[0] = x;
      k = 0;
    } else if (x >= q_[4]) {
      q_[4] = x > q_[4] ? x : q_[4];
      k = 3;
    } else {
      k = 0;
      while (k < 3 && x >= q_[k + 1])
        ++k;
    }
    for (int i = k + 1; i < 5; ++i)
      n_[i] += 1.0;
    for (int i = 0; i < 5; ++i)
      np_[i] += dn_[i];
    for (int i = 1; i <= 3; ++i) {
      const double d = np_[i] - n_[i];
      if ((d >= 1.0 && n_[i + 1] - n_[i] > 1.0) || (d <= -1.0 && n_[i - 1] - n_[i] < -1.0)) {
        const double s = d >= 0 ? 1.0 : -1.0;
        const double qp = parabolic(i, s);
        q_[i] = (q_[i - 1] < qp && qp < q_[i + 1]) ? qp : linear(i, s);
        n_[i] += s;
      }
    }
  }

  // The estimate (exact while fewer than five samples: the order statistic nearest p).
  [[nodiscard]] constexpr double value() const noexcept {
    if (count_ == 0)
      return 0.0;
    if (count_ < 5) {
      const auto idx = static_cast<std::uint64_t>(p_ * static_cast<double>(count_ - 1) + 0.5);
      return q_[idx];
    }
    return q_[2];
  }
  [[nodiscard]] constexpr std::uint64_t count() const noexcept { return count_; }

private:
  constexpr double parabolic(int i, double s) const noexcept {
    return q_[i] + s / (n_[i + 1] - n_[i - 1]) *
                       ((n_[i] - n_[i - 1] + s) * (q_[i + 1] - q_[i]) / (n_[i + 1] - n_[i]) +
                        (n_[i + 1] - n_[i] - s) * (q_[i] - q_[i - 1]) / (n_[i] - n_[i - 1]));
  }
  constexpr double linear(int i, double s) const noexcept {
    const int j = i + static_cast<int>(s);
    return q_[i] + s * (q_[j] - q_[i]) / (n_[j] - n_[i]);
  }

  double p_;
  double dn_[5];
  double q_[5]{};
  double n_[5]{};
  double np_[5]{};
  std::uint64_t count_ = 0;
};

} // namespace vtr::robust
