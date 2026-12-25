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
  constexpr bool factor(const matrix<N, N>& a) noexcept;
  [[nodiscard]] constexpr bool ok() const noexcept { return ok_; }
  template <std::size_t K>
  [[nodiscard]] constexpr matrix<N, K> solve(matrix<N, K> b) const noexcept;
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
  constexpr bool factor(const matrix<N, N>& a) noexcept;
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
  constexpr bool factor(const matrix<N, N>& p) noexcept;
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

namespace detail {
template <std::size_t R, std::size_t C>
constexpr bool all_finite(const matrix<R, C>& m) noexcept {
  for (const double v : m.a)
    if (!fmath::isfinite(v))
      return false;
  return true;
}
// Infinite, or a NaN, when a value is, and infinite when the sum of its squares is.
template <std::size_t R, std::size_t C>
constexpr std::array<double, C> column_norms(const matrix<R, C>& m) noexcept {
  std::array<double, C> norms{};
  for (std::size_t j = 0; j < C; ++j) {
    double s = 0.0;
    for (std::size_t i = 0; i < R; ++i)
      s += m(i, j) * m(i, j);
    norms[j] = fmath::sqrt(s);
  }
  return norms;
}
} // namespace detail

// Least squares min |A x - b|, M >= N, by Householder QR.
template <std::size_t M, std::size_t N>
struct lstsq_result {
  vector<N> x;
  double residual_norm2 = 0.0; // |A x - b|^2
  bool full_rank = false;      // x is the answer; when false, x is zero
  // False when a value of A or b is a NaN or infinite, or the squares of the values are too
  // large for a double (from about 1e150). full_rank is false then too, whatever the rank.
  bool finite = true;
};

// rcond: a column counts as dependent (the result then has full_rank false and x zero) when
// the columns before it leave at most rcond of its own norm. So neither a column's unit nor
// that of the others matters: ones beside seconds since 1970 are two columns, in either order.
template <std::size_t M, std::size_t N>
constexpr lstsq_result<M, N> lstsq(matrix<M, N> a, vector<M> b, double rcond = 1e-12) noexcept;

// Non-negative least squares (Lawson and Hanson's active-set algorithm): min |A x - b|
// subject to x >= 0. Converges in finitely many steps; bounded here by 3N + 1 outer and
// N + 1 inner iterations. Columns entering the passive set are solved by lstsq.
template <std::size_t M, std::size_t N>
struct nnls_result {
  vector<N> x;                 // never negative; zero when `finite` is false
  double residual_norm2 = 0.0; // |A x - b|^2
  // x is the best answer, to rounding. False when the iterations ran out: x is then the
  // best one so far. False too when `finite` is.
  bool converged = false;
  // The columns of A do not depend on each other (lstsq's rule), so x is the only best answer.
  // When false there may be others that fit as well. x is the best one found either way.
  bool full_rank = false;
  bool finite = true; // as lstsq_result's
};

// The search ends when no column at zero has a gradient above the rounding error that the
// gradient itself can have, so data that fit exactly end it too. Where a product of a column
// and b is below 1e-308, as with two values below 1e-154, it counts as 0: x stays 0 there.
template <std::size_t M, std::size_t N>
constexpr nnls_result<M, N> nnls(const matrix<M, N>& a, const vector<M>& b) noexcept;

} // namespace vtr::linalg

#include <vtr/linalg/detail/linalg_impl.hpp> // IWYU pragma: export
