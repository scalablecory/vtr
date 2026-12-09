// Fixed-size dense linear algebra in double precision (decision 0032): the matrices of
// clock estimators (states of 2 to 8), with every dimension a template parameter, no
// allocation and no exceptions.
//
//   matrix<R, C>, vector<N>     row-major value types; + - * transpose, outer products
//   ldlt<N>                     A = L D L^T for symmetric A (no square roots); solve,
//                               determinant sign, positive-definiteness check
//   cholesky<N>                 A = L L^T; solve; the factor for whitening
//   ud<N>                       P = U D U^T, U unit upper triangular (the Kalman form)
//   lstsq<M, N>                 min |A x - b| by Householder QR (the condition number
//                               is not squared, unlike the normal equations); rank check
//   nnls<M, N>                  min |A x - b| subject to x >= 0 (Lawson and Hanson 1974)
//
// Factorizations report failure (not positive definite, rank deficient) instead of
// producing NaN: a covariance that has lost definiteness is an estimator fault the caller
// must see.
#pragma once

#include <array>
#include <cstddef>

#include <vtr/fmath/fmath.hpp>

namespace vtr::linalg {

template <std::size_t R, std::size_t C>
struct matrix {
  static constexpr std::size_t rows = R;
  static constexpr std::size_t cols = C;
  std::array<double, R * C> a{};

  constexpr double& operator()(std::size_t i, std::size_t j) noexcept { return a[i * C + j]; }
  constexpr double operator()(std::size_t i, std::size_t j) const noexcept { return a[i * C + j]; }
  // Vectors: one index.
  constexpr double& operator[](std::size_t i) noexcept
    requires(C == 1)
  {
    return a[i];
  }
  constexpr double operator[](std::size_t i) const noexcept
    requires(C == 1)
  {
    return a[i];
  }

  static constexpr matrix identity() noexcept
    requires(R == C)
  {
    matrix m;
    for (std::size_t i = 0; i < R; ++i)
      m(i, i) = 1.0;
    return m;
  }
  static constexpr matrix diagonal(const std::array<double, R>& d) noexcept
    requires(R == C)
  {
    matrix m;
    for (std::size_t i = 0; i < R; ++i)
      m(i, i) = d[i];
    return m;
  }

  friend constexpr matrix operator+(matrix x, const matrix& y) noexcept {
    for (std::size_t i = 0; i < R * C; ++i)
      x.a[i] += y.a[i];
    return x;
  }
  friend constexpr matrix operator-(matrix x, const matrix& y) noexcept {
    for (std::size_t i = 0; i < R * C; ++i)
      x.a[i] -= y.a[i];
    return x;
  }
  friend constexpr matrix operator*(double s, matrix x) noexcept {
    for (auto& v : x.a)
      v *= s;
    return x;
  }
  template <std::size_t K>
  friend constexpr matrix<R, K> operator*(const matrix& x, const matrix<C, K>& y) noexcept {
    matrix<R, K> r;
    for (std::size_t i = 0; i < R; ++i)
      for (std::size_t k = 0; k < C; ++k) {
        const double xik = x(i, k);
        if (xik == 0.0)
          continue;
        for (std::size_t j = 0; j < K; ++j)
          r(i, j) += xik * y(k, j);
      }
    return r;
  }
  friend constexpr bool operator==(const matrix&, const matrix&) noexcept = default;
};

template <std::size_t N>
using vector = matrix<N, 1>;

template <std::size_t R, std::size_t C>
constexpr matrix<C, R> transpose(const matrix<R, C>& m) noexcept {
  matrix<C, R> t;
  for (std::size_t i = 0; i < R; ++i)
    for (std::size_t j = 0; j < C; ++j)
      t(j, i) = m(i, j);
  return t;
}

template <std::size_t N>
constexpr double dot(const vector<N>& x, const vector<N>& y) noexcept {
  double s = 0.0;
  for (std::size_t i = 0; i < N; ++i)
    s += x[i] * y[i];
  return s;
}

// x y^T
template <std::size_t N, std::size_t M>
constexpr matrix<N, M> outer(const vector<N>& x, const vector<M>& y) noexcept {
  matrix<N, M> r;
  for (std::size_t i = 0; i < N; ++i)
    for (std::size_t j = 0; j < M; ++j)
      r(i, j) = x[i] * y[j];
  return r;
}

// (A + A^T) / 2: removes the asymmetry rounding leaves in a covariance.
template <std::size_t N>
constexpr matrix<N, N> symmetrize(matrix<N, N> a) noexcept {
  for (std::size_t i = 0; i < N; ++i)
    for (std::size_t j = i + 1; j < N; ++j)
      a(i, j) = a(j, i) = 0.5 * (a(i, j) + a(j, i));
  return a;
}

// A = L D L^T, L unit lower triangular. Reads the lower triangle of A.
template <std::size_t N>
class ldlt {
public:
  // False when a pivot is not positive (A not positive definite, to working precision).
  constexpr bool factor(const matrix<N, N>& a) noexcept {
    ok_ = false;
    l_ = matrix<N, N>::identity();
    for (std::size_t j = 0; j < N; ++j) {
      double dj = a(j, j);
      for (std::size_t k = 0; k < j; ++k)
        dj -= l_(j, k) * l_(j, k) * d_[k];
      if (!(dj > 0.0))
        return false;
      d_[j] = dj;
      for (std::size_t i = j + 1; i < N; ++i) {
        double v = a(i, j);
        for (std::size_t k = 0; k < j; ++k)
          v -= l_(i, k) * l_(j, k) * d_[k];
        l_(i, j) = v / dj;
      }
    }
    ok_ = true;
    return true;
  }
  [[nodiscard]] constexpr bool ok() const noexcept { return ok_; }
  template <std::size_t K>
  [[nodiscard]] constexpr matrix<N, K> solve(matrix<N, K> b) const noexcept {
    for (std::size_t c = 0; c < K; ++c) {
      for (std::size_t i = 0; i < N; ++i) // L y = b
        for (std::size_t k = 0; k < i; ++k)
          b(i, c) -= l_(i, k) * b(k, c);
      for (std::size_t i = 0; i < N; ++i) // D z = y
        b(i, c) /= d_[i];
      for (std::size_t i = N; i-- > 0;) // L^T x = z
        for (std::size_t k = i + 1; k < N; ++k)
          b(i, c) -= l_(k, i) * b(k, c);
    }
    return b;
  }
  [[nodiscard]] constexpr const matrix<N, N>& l() const noexcept { return l_; }
  [[nodiscard]] constexpr const std::array<double, N>& d() const noexcept { return d_; }
  // log det A = sum log d_i.
  [[nodiscard]] constexpr double log_det() const noexcept {
    double s = 0.0;
    for (const double v : d_)
      s += fmath::log(v);
    return s;
  }

private:
  matrix<N, N> l_{};
  std::array<double, N> d_{};
  bool ok_ = false;
};

// A = L L^T. Reads the lower triangle of A.
template <std::size_t N>
class cholesky {
public:
  constexpr bool factor(const matrix<N, N>& a) noexcept {
    ok_ = false;
    l_ = {};
    for (std::size_t j = 0; j < N; ++j) {
      double s = a(j, j);
      for (std::size_t k = 0; k < j; ++k)
        s -= l_(j, k) * l_(j, k);
      if (!(s > 0.0))
        return false;
      const double ljj = fmath::sqrt(s);
      l_(j, j) = ljj;
      for (std::size_t i = j + 1; i < N; ++i) {
        double v = a(i, j);
        for (std::size_t k = 0; k < j; ++k)
          v -= l_(i, k) * l_(j, k);
        l_(i, j) = v / ljj;
      }
    }
    ok_ = true;
    return true;
  }
  [[nodiscard]] constexpr bool ok() const noexcept { return ok_; }
  // Solves L y = b (whitening).
  template <std::size_t K>
  [[nodiscard]] constexpr matrix<N, K> solve_lower(matrix<N, K> b) const noexcept {
    for (std::size_t c = 0; c < K; ++c)
      for (std::size_t i = 0; i < N; ++i) {
        for (std::size_t k = 0; k < i; ++k)
          b(i, c) -= l_(i, k) * b(k, c);
        b(i, c) /= l_(i, i);
      }
    return b;
  }
  template <std::size_t K>
  [[nodiscard]] constexpr matrix<N, K> solve(const matrix<N, K>& b) const noexcept {
    matrix<N, K> y = solve_lower(b);
    for (std::size_t c = 0; c < K; ++c)
      for (std::size_t i = N; i-- > 0;) {
        for (std::size_t k = i + 1; k < N; ++k)
          y(i, c) -= l_(k, i) * y(k, c);
        y(i, c) /= l_(i, i);
      }
    return y;
  }
  [[nodiscard]] constexpr const matrix<N, N>& l() const noexcept { return l_; }

private:
  matrix<N, N> l_{};
  bool ok_ = false;
};

// P = U D U^T with U unit upper triangular and D diagonal (the Bierman-Thornton form).
template <std::size_t N>
struct ud {
  matrix<N, N> u = matrix<N, N>::identity();
  std::array<double, N> d{};

  // Factors a symmetric positive definite P (reads its upper triangle). False when P is
  // not positive definite.
  constexpr bool factor(const matrix<N, N>& p) noexcept {
    matrix<N, N> a = p;
    u = matrix<N, N>::identity();
    d = {};
    for (std::size_t j = N; j-- > 0;) {
      const double dj = a(j, j);
      if (!(dj > 0.0))
        return false;
      d[j] = dj;
      for (std::size_t i = 0; i < j; ++i)
        u(i, j) = a(i, j) / dj;
      for (std::size_t i = 0; i < j; ++i)
        for (std::size_t k = 0; k <= i; ++k) {
          a(k, i) -= u(k, j) * dj * u(i, j);
          a(i, k) = a(k, i);
        }
    }
    return true;
  }
  // U D U^T.
  [[nodiscard]] constexpr matrix<N, N> compose() const noexcept {
    matrix<N, N> p;
    for (std::size_t i = 0; i < N; ++i)
      for (std::size_t j = i; j < N; ++j) {
        double s = 0.0;
        for (std::size_t k = j; k < N; ++k) // u(i,k), u(j,k) nonzero for k >= j >= i
          s += u(i, k) * d[k] * u(j, k);
        p(i, j) = p(j, i) = s;
      }
    return p;
  }
};

// Least squares min |A x - b|, M >= N, by Householder QR.
template <std::size_t M, std::size_t N>
struct lstsq_result {
  vector<N> x;
  double residual_norm2 = 0.0; // |A x - b|^2
  bool full_rank = false;
};

// rcond: a column whose remaining norm falls below rcond times the largest column norm
// counts as dependent (the result then has full_rank false and x is not meaningful).
template <std::size_t M, std::size_t N>
constexpr lstsq_result<M, N> lstsq(matrix<M, N> a, vector<M> b, double rcond = 1e-12) noexcept {
  static_assert(M >= N, "linalg::lstsq: needs at least as many rows as unknowns");
  lstsq_result<M, N> r;
  double max_norm = 0.0;
  for (std::size_t j = 0; j < N; ++j) {
    double s = 0.0;
    for (std::size_t i = 0; i < M; ++i)
      s += a(i, j) * a(i, j);
    max_norm = fmath::sqrt(s) > max_norm ? fmath::sqrt(s) : max_norm;
  }
  std::array<double, N> diag{};
  for (std::size_t k = 0; k < N; ++k) {
    // Householder vector for column k, rows k..M-1, scaled to avoid overflow.
    double scale = 0.0;
    for (std::size_t i = k; i < M; ++i)
      scale = fmath::fabs(a(i, k)) > scale ? fmath::fabs(a(i, k)) : scale;
    if (!(scale > rcond * max_norm) || max_norm == 0.0)
      return r; // rank deficient
    double s = 0.0;
    for (std::size_t i = k; i < M; ++i) {
      a(i, k) /= scale;
      s += a(i, k) * a(i, k);
    }
    double alpha = fmath::sqrt(s);
    if (a(k, k) > 0)
      alpha = -alpha;
    // v = x - alpha e1, stored in a(k.., k); H = I - 2 v v^T / (v^T v)
    a(k, k) -= alpha;
    const double vtv = s - 2.0 * alpha * (a(k, k) + alpha) + alpha * alpha;
    diag[k] = alpha * scale;
    if (fmath::fabs(diag[k]) <= rcond * max_norm)
      return r;
    for (std::size_t j = k + 1; j < N; ++j) {
      double t = 0.0;
      for (std::size_t i = k; i < M; ++i)
        t += a(i, k) * a(i, j);
      t = 2.0 * t / vtv;
      for (std::size_t i = k; i < M; ++i)
        a(i, j) -= t * a(i, k);
    }
    double t = 0.0;
    for (std::size_t i = k; i < M; ++i)
      t += a(i, k) * b[i];
    t = 2.0 * t / vtv;
    for (std::size_t i = k; i < M; ++i)
      b[i] -= t * a(i, k);
  }
  // R x = (Q^T b)[0..N): R's diagonal is diag, above it a(i, j).
  for (std::size_t i = N; i-- > 0;) {
    double v = b[i];
    for (std::size_t j = i + 1; j < N; ++j)
      v -= a(i, j) * r.x[j];
    r.x[i] = v / diag[i];
  }
  for (std::size_t i = N; i < M; ++i)
    r.residual_norm2 += b[i] * b[i];
  r.full_rank = true;
  return r;
}

// Non-negative least squares (Lawson and Hanson's active-set algorithm): min |A x - b|
// subject to x >= 0. Converges in finitely many steps; bounded here by 3N outer and
// 3N inner iterations. Columns entering the passive set are solved by lstsq.
template <std::size_t M, std::size_t N>
struct nnls_result {
  vector<N> x;
  double residual_norm2 = 0.0;
  bool converged = false;
};

template <std::size_t M, std::size_t N>
constexpr nnls_result<M, N> nnls(const matrix<M, N>& a, const vector<M>& b) noexcept {
  nnls_result<M, N> r;
  std::array<bool, N> passive{};
  vector<N> x;
  auto subproblem = [&](vector<N>& z) -> bool {
    // Least squares over the passive columns only (others fixed at zero): solve with
    // the inactive columns zeroed and their unknowns pinned by identity rows.
    matrix<M + N, N> ap;
    vector<M + N> bp;
    for (std::size_t i = 0; i < M; ++i) {
      for (std::size_t j = 0; j < N; ++j)
        ap(i, j) = passive[j] ? a(i, j) : 0.0;
      bp[i] = b[i];
    }
    double scale = 0.0;
    for (const double v : a.a)
      scale = fmath::fabs(v) > scale ? fmath::fabs(v) : scale;
    for (std::size_t j = 0; j < N; ++j)
      ap(M + j, j) = passive[j] ? 0.0 : (scale > 0 ? scale : 1.0);
    const auto s = lstsq(ap, bp);
    z = s.x;
    for (std::size_t j = 0; j < N; ++j)
      if (!passive[j])
        z[j] = 0.0;
    return s.full_rank;
  };
  for (std::size_t outer_it = 0; outer_it < 3 * N + 1; ++outer_it) {
    // Gradient w = A^T (b - A x).
    vector<M> res = b - a * x;
    vector<N> w = transpose(a) * res;
    std::size_t best = N;
    double wmax = 0.0;
    double wscale = 0.0;
    for (std::size_t j = 0; j < N; ++j)
      wscale = fmath::fabs(w[j]) > wscale ? fmath::fabs(w[j]) : wscale;
    for (std::size_t j = 0; j < N; ++j)
      if (!passive[j] && w[j] > wmax && w[j] > 1e-14 * (wscale + 1e-300)) {
        wmax = w[j];
        best = j;
      }
    if (best == N) { // Kuhn-Tucker conditions hold
      r.converged = true;
      break;
    }
    passive[best] = true;
    for (std::size_t inner = 0; inner < 3 * N + 1; ++inner) {
      vector<N> z;
      if (!subproblem(z)) {
        passive[best] = false; // dependent column: leave it out
        break;
      }
      bool feasible = true;
      for (std::size_t j = 0; j < N; ++j)
        if (passive[j] && z[j] <= 0.0)
          feasible = false;
      if (feasible) {
        x = z;
        break;
      }
      // Step from x toward z as far as feasibility allows; drop the columns that hit 0.
      double alpha = 1.0;
      for (std::size_t j = 0; j < N; ++j)
        if (passive[j] && z[j] <= 0.0) {
          const double t = x[j] / (x[j] - z[j]);
          alpha = t < alpha ? t : alpha;
        }
      for (std::size_t j = 0; j < N; ++j) {
        x[j] += alpha * (z[j] - x[j]);
        if (passive[j] && x[j] <= 1e-300) {
          passive[j] = false;
          x[j] = 0.0;
        }
      }
    }
  }
  r.x = x;
  const vector<M> res = b - a * x;
  r.residual_norm2 = dot(res, res);
  return r;
}

} // namespace vtr::linalg
