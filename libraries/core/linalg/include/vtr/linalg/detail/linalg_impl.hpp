// The bodies of linalg.hpp's functions. Their declarations and contracts are in
// `../linalg.hpp`, which includes this file at its end; included first, it includes
// linalg.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/linalg/linalg.hpp> // IWYU pragma: keep

namespace vtr::linalg {

template <std::size_t N>
constexpr bool ldlt<N>::factor(const matrix<N, N>& a) noexcept {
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

template <std::size_t N>
template <std::size_t K>
constexpr matrix<N, K> ldlt<N>::solve(matrix<N, K> b) const noexcept {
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

template <std::size_t N>
constexpr bool cholesky<N>::factor(const matrix<N, N>& a) noexcept {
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

template <std::size_t N>
constexpr bool ud<N>::factor(const matrix<N, N>& p) noexcept {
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

template <std::size_t M, std::size_t N>
constexpr lstsq_result<M, N> lstsq(matrix<M, N> a, vector<M> b, double rcond) noexcept {
  static_assert(M >= N, "linalg::lstsq: needs at least as many rows as unknowns");
  lstsq_result<M, N> result;
  result.finite = detail::all_finite(a) && detail::all_finite(b);
  if (!result.finite)
    return result;
  const std::array<double, N> norm = detail::column_norms(a);
  for (const double n : norm)
    result.finite = result.finite && fmath::isfinite(n);
  if (!result.finite)
    return result;
  std::array<double, N> diag{};
  for (std::size_t k = 0; k < N; ++k) {
    // Householder vector for column k, rows k..M-1, scaled to avoid overflow.
    double scale = 0.0;
    for (std::size_t i = k; i < M; ++i)
      scale = fmath::fabs(a(i, k)) > scale ? fmath::fabs(a(i, k)) : scale;
    if (scale == 0.0)
      return result; // rank deficient, exactly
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
    if (fmath::fabs(diag[k]) <= rcond * norm[k]) // |diag[k]| is what is left of the column
      return result;                             // rank deficient, to rounding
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
      v -= a(i, j) * result.x[j];
    result.x[i] = v / diag[i];
  }
  for (std::size_t i = N; i < M; ++i)
    result.residual_norm2 += b[i] * b[i];
  if (!detail::all_finite(result.x) || !fmath::isfinite(result.residual_norm2)) { // overflowed
    result = {};
    result.finite = false;
    return result;
  }
  result.full_rank = true;
  return result;
}

template <std::size_t M, std::size_t N>
constexpr nnls_result<M, N> nnls(const matrix<M, N>& a, const vector<M>& b) noexcept {
  nnls_result<M, N> result;
  result.finite = detail::all_finite(a) && detail::all_finite(b);
  if (!result.finite)
    return result;
  // The columns' norms and b's: what the gradient's rounding error is measured with.
  const std::array<double, N> column = detail::column_norms(a);
  const double b_norm = fmath::sqrt(dot(b, b));
  result.finite = fmath::isfinite(b_norm);
  for (const double norm : column)
    result.finite = result.finite && fmath::isfinite(norm);
  if (!result.finite)
    return result;
  std::array<bool, N> passive{};
  vector<N> answer;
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
    for (std::size_t j = 0; j < N; ++j)
      ap(M + j, j) = passive[j] ? 0.0 : 1.0;
    const auto s = lstsq(ap, bp);
    z = s.x;
    for (std::size_t j = 0; j < N; ++j)
      if (!passive[j])
        z[j] = 0.0;
    result.finite = s.finite;
    return s.full_rank;
  };
  for (std::size_t outer_it = 0; outer_it < 3 * N + 1; ++outer_it) {
    // Gradient w = A^T (b - A x).
    vector<M> res = b - a * answer;
    vector<N> w = transpose(a) * res;
    std::size_t best = N;
    double wmax = 0.0;
    double terms = b_norm; // what b - A x was added up from
    for (std::size_t j = 0; j < N; ++j)
      terms += column[j] * answer[j];
    // Nearly three times the most seen on 780,000 random problems of 2 x 2 to 60 x 6.
    constexpr double rounding = 2.0 * static_cast<double>(M + N) * 0x1p-52;
    for (std::size_t j = 0; j < N; ++j)
      if (!passive[j] && w[j] > wmax && w[j] > rounding * column[j] * terms) {
        wmax = w[j];
        best = j;
      }
    if (best == N) { // Kuhn-Tucker conditions hold
      result.converged = true;
      break;
    }
    passive[best] = true;
    for (std::size_t inner = 0; inner < N + 1; ++inner) { // each but the last drops a column
      vector<N> z;
      if (!subproblem(z)) {
        if (!result.finite)
          return result;       // the answer itself is too large
        passive[best] = false; // dependent column: leave it out
        break;
      }
      bool feasible = true;
      for (std::size_t j = 0; j < N; ++j)
        if (passive[j] && z[j] <= 0.0)
          feasible = false;
      if (feasible) {
        answer = z;
        break;
      }
      // Step from the answer toward z as far as feasibility allows; drop the columns that hit 0.
      // The one that limits the step does, even when rounding leaves a little of it.
      double alpha = 1.0;
      std::size_t limit = N;
      for (std::size_t j = 0; j < N; ++j)
        if (passive[j] && z[j] <= 0.0) {
          const double t = answer[j] > 0.0 ? answer[j] / (answer[j] - z[j]) : 0.0;
          if (limit == N || t < alpha) {
            alpha = t;
            limit = j;
          }
        }
      for (std::size_t j = 0; j < N; ++j) {
        answer[j] += alpha * (z[j] - answer[j]);
        if (passive[j] && (j == limit || answer[j] <= 0.0)) {
          passive[j] = false;
          answer[j] = 0.0;
        }
      }
    }
  }
  const vector<M> res = b - a * answer;
  result.residual_norm2 = dot(res, res);
  if (!fmath::isfinite(result.residual_norm2)) { // overflowed on the way
    result = {};
    result.finite = false;
    return result;
  }
  result.x = answer;
  // The columns are independent if lstsq can take all of them at once. What it answers then
  // is not x, so neither is what it says of `finite`.
  passive.fill(true);
  result.full_rank = subproblem(answer);
  result.finite = true;
  return result;
}

} // namespace vtr::linalg
