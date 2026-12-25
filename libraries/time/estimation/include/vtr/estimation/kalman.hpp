// A linear Kalman filter in Bierman-Thornton UD form (decision 0032): the covariance is
// kept as P = U D U^T (U unit upper triangular, D diagonal) and never formed during the
// updates, so it stays symmetric and positive definite with clock variances spanning 30
// decades (phase 1e-18 s^2, frequency 1e-24, drift 1e-36 1/s^2).
//
//   predict(F, Q)       x = F x, P = F P F^T + Q by Thornton's modified weighted
//                       Gram-Schmidt; Q may be singular (a model without random-run FM)
//   update(h, z, r)     one scalar measurement z = h x + v, var(v) = r, by Bierman's
//                       algorithm; returns the innovation and its variance (for NIS
//                       gating, see robust/consistency.hpp)
//   preview(h, z, r)    the innovation without updating (gate first, then update)
//   Vector measurements with diagonal R are applied as successive scalar updates;
//   decorrelate a full R first (whiten with its Cholesky factor).
//
// References: Bierman, "Factorization Methods for Discrete Sequential Estimation" (1977);
// Thornton and Bierman (1975); Grewal and Andrews, "Kalman Filtering" (UD sections).
#pragma once

#include <array>
#include <cstddef>

#include <vtr/linalg/linalg.hpp>

namespace vtr::estimation {

struct innovation {
  double residual = 0.0; // z - h x (before the update)
  double variance = 0.0; // h P h^T + r
};

namespace detail {
// U D U^T of a symmetric positive semidefinite matrix: zero pivots give zero columns.
template <std::size_t N>
constexpr linalg::ud<N> ud_psd(const linalg::matrix<N, N>& p) noexcept {
  linalg::ud<N> f;
  linalg::matrix<N, N> a = p;
  f.u = linalg::matrix<N, N>::identity();
  double scale = 0.0;
  for (std::size_t i = 0; i < N; ++i)
    scale = a(i, i) > scale ? a(i, i) : scale;
  for (std::size_t left = N; left > 0; --left) {
    const std::size_t j = left - 1;
    const double dj = a(j, j);
    if (!(dj > 1e-300 + scale * 1e-30)) { // a zero (to rounding) direction
      f.d[j] = 0.0;
      continue;
    }
    f.d[j] = dj;
    for (std::size_t i = 0; i < j; ++i)
      f.u(i, j) = a(i, j) / dj;
    for (std::size_t i = 0; i < j; ++i)
      for (std::size_t k = 0; k <= i; ++k)
        a(k, i) -= f.u(k, j) * dj * f.u(i, j); // only the upper triangle is read
  }
  return f;
}
} // namespace detail

template <std::size_t N>
class ud_kalman {
public:
  using vec = linalg::vector<N>;
  using mat = linalg::matrix<N, N>;

  // Initial state and covariance (P0 positive definite). False if P0 is not.
  constexpr bool init(const vec& x0, const mat& p0) noexcept {
    x_ = x0;
    linalg::ud<N> f;
    if (!f.factor(p0))
      return false;
    u_ = f.u;
    d_ = f.d;
    return true;
  }

  constexpr void predict(const mat& f, const mat& q) noexcept {
    x_ = f * x_;
    const linalg::ud<N> qf = detail::ud_psd(q);
    // W = [F U | Uq], weights [D | Dq]; MWGS from the last row up.
    linalg::matrix<N, 2 * N> w;
    std::array<double, 2 * N> dw{};
    const mat fu = f * u_;
    for (std::size_t i = 0; i < N; ++i)
      for (std::size_t j = 0; j < N; ++j) {
        w(i, j) = fu(i, j);
        w(i, N + j) = qf.u(i, j);
      }
    for (std::size_t j = 0; j < N; ++j) {
      dw[j] = d_[j];
      dw[N + j] = qf.d[j];
    }
    u_ = mat::identity();
    for (std::size_t k = N; k-- > 0;) {
      std::array<double, 2 * N> c{};
      double dk = 0.0;
      for (std::size_t j = 0; j < 2 * N; ++j) {
        c[j] = dw[j] * w(k, j);
        dk += w(k, j) * c[j];
      }
      d_[k] = dk;
      if (!(dk > 0.0)) { // no uncertainty left in this direction
        d_[k] = 0.0;
        for (std::size_t i = 0; i < k; ++i)
          u_(i, k) = 0.0;
        continue;
      }
      for (std::size_t i = 0; i < k; ++i) {
        double s = 0.0;
        for (std::size_t j = 0; j < 2 * N; ++j)
          s += w(i, j) * c[j];
        const double uik = s / dk;
        u_(i, k) = uik;
        for (std::size_t j = 0; j < 2 * N; ++j)
          w(i, j) -= uik * w(k, j);
      }
    }
  }

  [[nodiscard]] constexpr innovation preview(const vec& h, double z, double r) const noexcept {
    double s = r;
    // h P h^T = sum_j d_j (U^T h)_j^2
    for (std::size_t j = 0; j < N; ++j) {
      double fj = 0.0;
      for (std::size_t i = 0; i <= j; ++i)
        fj += u_(i, j) * h[i];
      s += d_[j] * fj * fj;
    }
    return {z - linalg::dot(h, x_), s};
  }

  // Bierman's scalar update. r > 0.
  constexpr innovation update(const vec& h, double z, double r) noexcept {
    const innovation inn = preview(h, z, r);
    std::array<double, N> f{}, v{}, b{};
    for (std::size_t j = 0; j < N; ++j) {
      for (std::size_t i = 0; i <= j; ++i)
        f[j] += u_(i, j) * h[i];
      v[j] = d_[j] * f[j];
    }
    double alpha = r + v[0] * f[0];
    d_[0] = d_[0] * r / alpha;
    b[0] = v[0];
    for (std::size_t j = 1; j < N; ++j) {
      const double beta = alpha;
      alpha += v[j] * f[j];
      const double lambda = -f[j] / beta;
      d_[j] = d_[j] * beta / alpha;
      b[j] = v[j];
      for (std::size_t i = 0; i < j; ++i) {
        const double uij = u_(i, j);
        u_(i, j) = uij + b[i] * lambda;
        b[i] += uij * v[j];
      }
    }
    const double gain_scale = inn.residual / alpha;
    for (std::size_t i = 0; i < N; ++i)
      x_[i] += b[i] * gain_scale;
    return inn;
  }

  [[nodiscard]] constexpr const vec& state() const noexcept { return x_; }
  constexpr void set_state(const vec& x) noexcept { x_ = x; }
  // Adds a known, noise-free change to the state (a control input B u applied between
  // measurements: the steering of the oscillator); the covariance is unchanged.
  constexpr void shift(const vec& delta) noexcept { x_ = x_ + delta; }
  [[nodiscard]] constexpr mat covariance() const noexcept {
    linalg::ud<N> f;
    f.u = u_;
    f.d = d_;
    return f.compose();
  }
  // Variance of state component i (diagonal of U D U^T) without forming P.
  [[nodiscard]] constexpr double variance(std::size_t i) const noexcept {
    double s = 0.0;
    for (std::size_t k = i; k < N; ++k)
      s += u_(i, k) * u_(i, k) * d_[k];
    return s;
  }
  [[nodiscard]] constexpr const mat& u() const noexcept { return u_; }
  [[nodiscard]] constexpr const std::array<double, N>& d() const noexcept { return d_; }

private:
  vec x_{};
  mat u_ = mat::identity();
  std::array<double, N> d_{};
};

} // namespace vtr::estimation
