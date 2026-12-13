// Regression and recursive estimation.
//
//   exact_line      y = a + b x over a sliding window of int64 pairs (x may be irregular:
//                   capture counts, timestamps), with exact sums so the slope, the
//                   prediction and the residual sum of squares are exact fractions and a
//                   window slides without any drift. The frequency of a clock from its
//                   phase samples, the rate between two counters from cross timestamps.
//   weighted_line   the same in double with weights (1 / variance per sample), by stable
//                   co-moment updates; the slope's and intercept's variances.
//   rls<N>          exponentially weighted recursive least squares, theta of N
//                   parameters, z = h^T theta + v; forgetting factor lambda in (0, 1].
//   abg_filter      the alpha-beta-gamma tracker of phase, frequency and drift (fixed
//                   gains), the cheap fallback to the Kalman filter.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include <vtr/core/panic.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/linalg/linalg.hpp>
#include <vtr/wide/wide.hpp>

namespace vtr::estimation {

struct exact_fraction {
  wide::Int<384> num;
  wide::UInt<384> den{1u};
  [[nodiscard]] constexpr double to_double() const noexcept {
    // Scale both to below 2^1000 before converting (their ratio is what matters).
    const std::size_t bw = num.magnitude().bit_width() > den.bit_width()
                               ? num.magnitude().bit_width()
                               : den.bit_width();
    const std::size_t sh = bw > 1000 ? bw - 1000 : 0;
    return (num >> sh).to_double() / (den >> sh).to_double();
  }
};

class exact_line {
public:
  struct sample {
    std::int64_t x;
    std::int64_t y;
  };

  // storage: the window (W pairs), owned by the caller.
  explicit exact_line(std::span<sample> storage) noexcept : ring_(storage) {
    VTR_ASSERT(!storage.empty());
  }

  // Adds (x, y), dropping the oldest pair when the window is full. |x - first x| and |y|
  // must stay below 2^62.
  void add(std::int64_t x, std::int64_t y) noexcept {
    if (!started_) {
      origin_ = x;
      started_ = true;
    }
    if (n_ == ring_.size()) {
      accumulate(ring_[head_], -1);
      ring_[head_] = {x, y};
      head_ = head_ + 1 == ring_.size() ? 0 : head_ + 1;
    } else {
      ring_[(head_ + n_) % ring_.size()] = {x, y};
      ++n_;
    }
    accumulate({x, y}, +1);
  }
  void clear() noexcept {
    n_ = head_ = 0;
    started_ = false;
    sx_ = sy_ = sxx_ = sxy_ = syy_ = {};
  }

  [[nodiscard]] std::size_t size() const noexcept { return n_; }

  // The slope b, exact; den is 0 when the x values are all equal (no slope).
  [[nodiscard]] exact_fraction slope() const noexcept {
    const W n(static_cast<std::int64_t>(n_));
    const W den = n * sxx_ - sx_ * sx_;
    const W num = n * sxy_ - sx_ * sy_;
    return den.negative() ? exact_fraction{-num, (-den).u} : exact_fraction{num, den.u};
  }
  // The fitted y at x, exact.
  [[nodiscard]] exact_fraction predict(std::int64_t x) const noexcept {
    const W n(static_cast<std::int64_t>(n_));
    const W den = n * sxx_ - sx_ * sx_;
    const W num = n * sxy_ - sx_ * sy_;
    const W xr = W(x) - W(origin_);
    // y = (Sy den + num (n x - Sx)) / (n den)
    W top = sy_ * den + num * (n * xr - sx_);
    W bot = n * den;
    if (bot.negative()) {
      top = -top;
      bot = -bot;
    }
    return {top, bot.u};
  }
  // The residual sum of squares of the fit, exact: ((n Syy - Sy^2) den - num^2) / (n den).
  [[nodiscard]] exact_fraction residual_ss() const noexcept {
    const W n(static_cast<std::int64_t>(n_));
    const W den = n * sxx_ - sx_ * sx_;
    const W num = n * sxy_ - sx_ * sy_;
    const W top = (n * syy_ - sy_ * sy_) * den - num * num;
    return {top, (n * den).u};
  }

private:
  using W = wide::Int<384>;
  void accumulate(sample s, int sign) noexcept {
    const W x = W(s.x) - W(origin_);
    const W y(s.y);
    if (sign > 0) {
      sx_ += x;
      sy_ += y;
      sxx_ += x * x;
      sxy_ += x * y;
      syy_ += y * y;
    } else {
      sx_ -= x;
      sy_ -= y;
      sxx_ -= x * x;
      sxy_ -= x * y;
      syy_ -= y * y;
    }
  }

  std::span<sample> ring_;
  std::size_t n_ = 0, head_ = 0;
  bool started_ = false;
  std::int64_t origin_ = 0;
  W sx_, sy_, sxx_, sxy_, syy_;
};

class weighted_line {
public:
  // (x, y) with weight w > 0; with w = 1 / var(y) the reported variances are absolute.
  constexpr void add(double x, double y, double w = 1.0) noexcept {
    if (!(w > 0.0))
      return;
    const double ws = wsum_ + w;
    const double dx = x - mx_;
    const double dy = y - my_;
    mx_ += dx * w / ws;
    my_ += dy * w / ws;
    cxx_ += w * dx * (x - mx_);
    cxy_ += w * dx * (y - my_);
    cyy_ += w * dy * (y - my_);
    wsum_ = ws;
    ++n_;
  }
  [[nodiscard]] constexpr std::size_t count() const noexcept { return n_; }
  [[nodiscard]] constexpr double slope() const noexcept { return cxy_ / cxx_; }
  [[nodiscard]] constexpr double predict(double x) const noexcept {
    return my_ + slope() * (x - mx_);
  }
  // Weighted residual sum of squares.
  [[nodiscard]] constexpr double residual_ss() const noexcept { return cyy_ - cxy_ * cxy_ / cxx_; }
  // With inverse-variance weights: var(slope) = 1 / Cxx; var(prediction at x) =
  // 1 / W + (x - mean_x)^2 / Cxx.
  [[nodiscard]] constexpr double slope_variance() const noexcept { return 1.0 / cxx_; }
  [[nodiscard]] constexpr double predict_variance(double x) const noexcept {
    return 1.0 / wsum_ + (x - mx_) * (x - mx_) / cxx_;
  }

private:
  std::size_t n_ = 0;
  double wsum_ = 0.0, mx_ = 0.0, my_ = 0.0, cxx_ = 0.0, cxy_ = 0.0, cyy_ = 0.0;
};

template <std::size_t N>
class rls {
public:
  using vec = linalg::vector<N>;
  using mat = linalg::matrix<N, N>;

  // p0: initial covariance scale (large: little trust in theta0); lambda in (0, 1].
  constexpr rls(const vec& theta0, double p0, double lambda) noexcept
      : theta_(theta0), p_(p0 * mat::identity()), lambda_(lambda), p0_(p0) {}
  // A prior variance per parameter. Each diagonal entry of P is also capped at its prior
  // (P scaled by a diagonal, which keeps it positive semidefinite), so a direction the
  // data do not excite does not wind up past what the prior allows: a parameter the
  // data are silent about takes no larger gain from noise than its prior variance gives.
  // The cap bounds the step size only; nothing pulls theta back toward theta0, so data
  // that excite a parameter only together with another (collinear regressors) can still
  // move it away from theta0 over many updates.
  constexpr rls(const vec& theta0, const vec& prior_variance, double lambda) noexcept
      : theta_(theta0), p_(mat{}), lambda_(lambda), p0_(0.0), cap_(prior_variance),
        per_parameter_(true) {
    for (std::size_t i = 0; i < N; ++i)
      p_(i, i) = prior_variance[i];
  }

  // One measurement z = h^T theta + v. Returns the a-priori residual.
  constexpr double update(const vec& h, double z) noexcept {
    const vec ph = p_ * h;
    const double s = lambda_ + linalg::dot(h, ph);
    const vec k = (1.0 / s) * ph;
    const double e = z - linalg::dot(h, theta_);
    theta_ = theta_ + e * k;
    p_ = linalg::symmetrize((1.0 / lambda_) * (p_ - linalg::outer(k, ph)));
    if (per_parameter_) {
      vec scale{};
      for (std::size_t i = 0; i < N; ++i)
        scale[i] = p_(i, i) > cap_[i] ? fmath::sqrt(cap_[i] / p_(i, i)) : 1.0;
      for (std::size_t i = 0; i < N; ++i)
        for (std::size_t j = 0; j < N; ++j)
          p_(i, j) *= scale[i] * scale[j];
      return e;
    }
    // Covariance windup: without excitation P grows as lambda^-n; cap its trace.
    double tr = 0.0;
    for (std::size_t i = 0; i < N; ++i)
      tr += p_(i, i);
    if (tr > N * p0_)
      p_ = (N * p0_ / tr) * p_;
    return e;
  }
  [[nodiscard]] constexpr const vec& theta() const noexcept { return theta_; }
  [[nodiscard]] constexpr const mat& covariance() const noexcept { return p_; }
  // Replaces the estimate (a value known better from elsewhere, such as a gain measured
  // directly); the covariance is kept, so later updates weigh the data as before.
  constexpr void set_theta(const vec& theta) noexcept { theta_ = theta; }

private:
  vec theta_;
  mat p_;
  double lambda_;
  double p0_;
  vec cap_{};
  bool per_parameter_ = false;
};

// Alpha-beta-gamma tracker for phase x, frequency y and drift d at a fixed interval tau.
class abg_filter {
public:
  constexpr abg_filter(double alpha, double beta, double gamma, double tau) noexcept
      : a_(alpha), b_(beta), g_(gamma), tau_(tau) {}
  // Critically damped gains from one smoothing parameter theta in (0, 1) (the discounted
  // least squares, or "fading memory", polynomial filter of order 2).
  static constexpr abg_filter fading_memory(double theta, double tau) noexcept {
    const double t = 1 - theta;
    return {1 - theta * theta * theta, 1.5 * t * t * (1 + theta), 0.5 * t * t * t, tau};
  }
  constexpr void init(double x, double y = 0.0, double d = 0.0) noexcept {
    x_ = x;
    y_ = y;
    d_ = d;
  }
  // Predicts one interval and corrects with measurement z; returns the residual.
  constexpr double update(double z) noexcept {
    const double xp = x_ + y_ * tau_ + d_ * tau_ * tau_ / 2;
    const double yp = y_ + d_ * tau_;
    const double e = z - xp;
    x_ = xp + a_ * e;
    y_ = yp + b_ * e / tau_;
    d_ += 2 * g_ * e / (tau_ * tau_);
    return e;
  }
  [[nodiscard]] constexpr double phase() const noexcept { return x_; }
  [[nodiscard]] constexpr double frequency() const noexcept { return y_; }
  [[nodiscard]] constexpr double drift() const noexcept { return d_; }

private:
  double a_, b_, g_, tau_;
  double x_ = 0.0, y_ = 0.0, d_ = 0.0;
};

} // namespace vtr::estimation
