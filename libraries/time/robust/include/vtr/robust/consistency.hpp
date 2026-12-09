// Filter consistency: the normalized innovation squared (NIS) of a Kalman filter.
//
// For an innovation nu (measurement minus prediction) with predicted covariance S, the
// NIS nu^T S^-1 nu is chi-squared with M degrees of freedom when the filter's model is
// right. Per sample it gates outliers (above the 1 - alpha quantile); averaged over a
// window of N samples, N times the mean is chi-squared with N M degrees of freedom, so a
// mean outside its two-sided bounds says the noise model is wrong: too large means the
// filter is overconfident (process or measurement noise underestimated), too small means
// it is too pessimistic.
#pragma once

#include <array>
#include <cstddef>

#include <vtr/fmath/fmath.hpp>
#include <vtr/linalg/linalg.hpp>

namespace vtr::robust {

template <std::size_t M>
constexpr double nis(const linalg::vector<M>& nu, const linalg::matrix<M, M>& s) noexcept {
  linalg::ldlt<M> f;
  if (!f.factor(s))
    return fmath::inf; // a covariance that is not positive definite: never consistent
  return linalg::dot(nu, f.solve(nu));
}
constexpr double nis(double nu, double s) noexcept { return s > 0.0 ? nu * nu / s : fmath::inf; }

// The per-sample gate: NIS above this is an outlier at false-alarm probability alpha.
constexpr double nis_gate(std::size_t dof, double alpha) noexcept {
  return fmath::chi2_quantile(1.0 - alpha, static_cast<double>(dof));
}

enum class consistency : signed char { too_small = -1, consistent = 0, too_large = 1, unknown = 2 };

// The mean NIS over the last N samples against its two-sided 1 - alpha bounds.
template <std::size_t N>
class nis_monitor {
public:
  constexpr nis_monitor(std::size_t dof, double alpha) noexcept
      : lo_(fmath::chi2_quantile(alpha / 2, static_cast<double>(N * dof)) / N),
        hi_(fmath::chi2_quantile(1.0 - alpha / 2, static_cast<double>(N * dof)) / N) {}

  constexpr void add(double v) noexcept {
    if (count_ == N)
      sum_ -= window_[head_];
    else
      ++count_;
    window_[head_] = v;
    sum_ += v;
    head_ = head_ + 1 == N ? 0 : head_ + 1;
    // Recompute the sum now and then so rounding in the sliding sum cannot accumulate.
    if (++since_ == 4 * N) {
      since_ = 0;
      sum_ = 0.0;
      for (std::size_t i = 0; i < count_; ++i)
        sum_ += window_[i];
    }
  }
  [[nodiscard]] constexpr double mean() const noexcept {
    return count_ ? sum_ / static_cast<double>(count_) : 0.0;
  }
  [[nodiscard]] constexpr consistency state() const noexcept {
    if (count_ < N)
      return consistency::unknown;
    const double m = mean();
    return m < lo_ ? consistency::too_small
                   : (m > hi_ ? consistency::too_large : consistency::consistent);
  }
  [[nodiscard]] constexpr double lower_bound() const noexcept { return lo_; }
  [[nodiscard]] constexpr double upper_bound() const noexcept { return hi_; }

private:
  double lo_, hi_;
  std::array<double, N> window_{};
  double sum_ = 0.0;
  std::size_t count_ = 0, head_ = 0, since_ = 0;
};

} // namespace vtr::robust
