// Streaming moments.
//
//   exact_moments      count, sum and sum of squares of int64 samples, exact (wide
//                      integers); mean and variance as exact ratios; merge() combines two
//                      accumulators exactly (per-source, per-hour, ... then pooled)
//   exact_covariance   the same for pairs: sums of x, y, xy, x^2, y^2
//   weighted_moments   double samples with weights (West 1979: numerically stable
//                      incremental weighted mean and variance); mergeable (Chan et al.)
//   ew_moments         exponentially weighted mean and variance (double), a bounded-memory
//                      tracker of a slowly changing level and spread
#pragma once

#include <cstdint>

#include <vtr/fmath/fmath.hpp>
#include <vtr/wide/wide.hpp>

namespace vtr::robust {

// An exact fraction num / den (den > 0).
struct fraction {
  wide::Int<256> num;
  wide::UInt<256> den{1u};
  [[nodiscard]] constexpr double to_double() const noexcept {
    // Both fit doubles' range for any accumulator here; one rounding each.
    return num.to_double() / den.to_double();
  }
};

class exact_moments {
public:
  constexpr void add(std::int64_t x) noexcept {
    ++n_;
    sum_ += wide::Int<192>(x);
    sumsq_ += wide::UInt<192>(wide::square(wide::Int<64>(x)));
  }
  constexpr void merge(const exact_moments& o) noexcept {
    n_ += o.n_;
    sum_ += o.sum_;
    sumsq_ += o.sumsq_;
  }
  [[nodiscard]] constexpr std::uint64_t count() const noexcept { return n_; }
  [[nodiscard]] constexpr const wide::Int<192>& sum() const noexcept { return sum_; }
  [[nodiscard]] constexpr const wide::UInt<192>& sum_of_squares() const noexcept { return sumsq_; }
  // sum / n.
  [[nodiscard]] constexpr fraction mean() const noexcept {
    return {wide::Int<256>(sum_), wide::UInt<256>(n_ ? n_ : 1)};
  }
  // Sample variance (n - 1 in the denominator): (n sum_sq - sum^2) / (n (n - 1)), exact.
  [[nodiscard]] constexpr fraction variance() const noexcept {
    if (n_ < 2)
      return {};
    using W = wide::Int<256>;
    const W num = W(wide::UInt<256>(sumsq_)) * W(n_) - W(sum_) * W(sum_);
    return {num, wide::UInt<256>(n_) * wide::UInt<256>(n_ - 1)};
  }

private:
  std::uint64_t n_ = 0;
  wide::Int<192> sum_;
  wide::UInt<192> sumsq_;
};

class exact_covariance {
public:
  constexpr void add(std::int64_t x, std::int64_t y) noexcept {
    ++n_;
    sx_ += wide::Int<192>(x);
    sy_ += wide::Int<192>(y);
    sxy_ += wide::Int<192>(wide::mul_full(wide::Int<64>(x), wide::Int<64>(y)));
    sxx_ += wide::Int<192>(wide::mul_full(wide::Int<64>(x), wide::Int<64>(x)));
    syy_ += wide::Int<192>(wide::mul_full(wide::Int<64>(y), wide::Int<64>(y)));
  }
  constexpr void merge(const exact_covariance& o) noexcept {
    n_ += o.n_;
    sx_ += o.sx_;
    sy_ += o.sy_;
    sxy_ += o.sxy_;
    sxx_ += o.sxx_;
    syy_ += o.syy_;
  }
  [[nodiscard]] constexpr std::uint64_t count() const noexcept { return n_; }
  // Sample covariance (n sum_xy - sum_x sum_y) / (n (n - 1)).
  [[nodiscard]] constexpr fraction covariance() const noexcept {
    if (n_ < 2)
      return {};
    using W = wide::Int<256>;
    return {W(sxy_) * W(n_) - W(sx_) * W(sy_), wide::UInt<256>(n_) * wide::UInt<256>(n_ - 1)};
  }
  // The Pearson correlation, rounded (0 when either variance is 0).
  [[nodiscard]] constexpr double correlation() const noexcept {
    using W = wide::Int<256>;
    const W c = W(sxy_) * W(n_) - W(sx_) * W(sy_);
    const W vx = W(sxx_) * W(n_) - W(sx_) * W(sx_);
    const W vy = W(syy_) * W(n_) - W(sy_) * W(sy_);
    if (vx.is_zero() || vy.is_zero())
      return 0.0;
    return c.to_double() / fmath::sqrt(vx.to_double()) / fmath::sqrt(vy.to_double());
  }
  // The least-squares slope of y on x: covariance / variance of x.
  [[nodiscard]] constexpr fraction slope() const noexcept {
    using W = wide::Int<256>;
    const W vx = W(sxx_) * W(n_) - W(sx_) * W(sx_);
    if (vx.is_zero())
      return {};
    const W c = W(sxy_) * W(n_) - W(sx_) * W(sy_);
    return vx.negative() ? fraction{-c, (-vx).u} : fraction{c, vx.u};
  }

private:
  std::uint64_t n_ = 0;
  wide::Int<192> sx_, sy_, sxy_, sxx_, syy_;
};

class weighted_moments {
public:
  // A sample with weight w > 0 (for example 1 / its variance).
  constexpr void add(double x, double w = 1.0) noexcept {
    if (!(w > 0.0))
      return;
    const double wsum = wsum_ + w;
    const double delta = x - mean_;
    const double r = delta * w / wsum;
    mean_ += r;
    m2_ += wsum_ * delta * r;
    wsum_ = wsum;
    w2sum_ += w * w;
    ++n_;
  }
  constexpr void merge(const weighted_moments& o) noexcept {
    if (o.wsum_ == 0.0)
      return;
    const double wsum = wsum_ + o.wsum_;
    const double delta = o.mean_ - mean_;
    mean_ += delta * o.wsum_ / wsum;
    m2_ += o.m2_ + delta * delta * wsum_ * o.wsum_ / wsum;
    wsum_ = wsum;
    w2sum_ += o.w2sum_;
    n_ += o.n_;
  }
  [[nodiscard]] constexpr std::uint64_t count() const noexcept { return n_; }
  [[nodiscard]] constexpr double mean() const noexcept { return mean_; }
  [[nodiscard]] constexpr double weight() const noexcept { return wsum_; }
  // Weighted variance about the mean with "reliability" weights (unbiased:
  // m2 / (W - sum w^2 / W)); for equal weights the sample variance.
  [[nodiscard]] constexpr double variance() const noexcept {
    const double denom = wsum_ - w2sum_ / wsum_;
    return denom > 0.0 ? m2_ / denom : 0.0;
  }
  // The variance of the weighted mean when weights are inverse variances: 1 / W.
  [[nodiscard]] constexpr double mean_variance() const noexcept {
    return wsum_ > 0.0 ? 1.0 / wsum_ : fmath::inf;
  }

private:
  std::uint64_t n_ = 0;
  double wsum_ = 0.0;
  double w2sum_ = 0.0;
  double mean_ = 0.0;
  double m2_ = 0.0;
};

// Exponentially weighted mean and variance with smoothing alpha in (0, 1]: each new
// sample has weight alpha, older ones decay by (1 - alpha) per sample. The first sample
// sets the mean.
class ew_moments {
public:
  constexpr explicit ew_moments(double alpha) noexcept : alpha_(alpha) {}
  constexpr void add(double x) noexcept {
    if (!started_) {
      mean_ = x;
      var_ = 0.0;
      started_ = true;
      return;
    }
    const double delta = x - mean_;
    mean_ += alpha_ * delta;
    var_ = (1.0 - alpha_) * (var_ + alpha_ * delta * delta);
  }
  [[nodiscard]] constexpr double mean() const noexcept { return mean_; }
  [[nodiscard]] constexpr double variance() const noexcept { return var_; }
  [[nodiscard]] constexpr bool started() const noexcept { return started_; }

private:
  double alpha_;
  double mean_ = 0.0;
  double var_ = 0.0;
  bool started_ = false;
};

} // namespace vtr::robust
