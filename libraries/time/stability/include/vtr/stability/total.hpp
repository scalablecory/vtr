// Batch estimators over a whole record of phase samples (a span), exact: overlapping
// AVAR and HVAR, and the Total family, which extends the record by reflection so that
// long averaging times have less bias and more degrees of freedom (NIST SP 1065, 5.2.11
// to 5.2.14; Howe, Greenhall).
//
//   avar     overlapping Allan variance                         N >= 2m + 1
//   hvar     overlapping Hadamard variance                      N >= 3m + 1
//   totvar   Total variance: x extended at both ends by odd     1 <= m <= N - 1
//            reflection (x*[-j] = 2x[0] - x[j]); N - 2 terms
//   mtotvar  Modified Total: each of the N - 3m + 1 segments of 3m samples has its
//            frequency offset removed (half-average slope), is extended to 9m samples
//            by even reflection, and contributes its 6m m-sample averaged second
//            differences                                        3m <= N
//   ttotvar  Time Total: tau^2 / 3 * mtotvar, in phase units squared
//   htotvar  Hadamard Total: mtotvar's construction on the fractional frequency
//            y[k] = (x[k+1] - x[k]) / tau0, so frequency drift is removed; m = 1 is HVAR
//                                                               3m <= N - 1
//
// Exactness: the half-average slope is a fraction with denominator L = h1 h2
// (h1 = floor(3m/2), h2 = ceil(3m/2)), so each segment is scaled by L and the scale is put
// back in the denominator. Every result is an exact ratio. Cost: O(N) for avar, hvar and
// totvar; O(N m) for mtotvar, ttotvar and htotvar, with O(1) memory (no scratch storage).
//
// Sums are kept in Acc bits (default 512); results are ratio<Acc + 128>. An input whose
// sums outgrow Acc returns error::overflow.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include <vtr/stability/ratio.hpp>

namespace vtr::stability {

namespace detail {

template <std::size_t Acc>
struct sum_of_squares {
  wide::UInt<Acc> sum;
  bool overflow = false;
  template <std::size_t B>
  constexpr void add(const wide::Int<B>& v) noexcept {
    const auto sq = wide::square(v);
    if constexpr (2 * B > Acc)
      if (sq.bit_width() > Acc) {
        overflow = true;
        return;
      }
    if (add_overflow(sum, wide::UInt<Acc>(sq), sum))
      overflow = true;
  }
};

template <std::size_t Acc>
constexpr result<ratio<Acc + 128>>
finish(const sum_of_squares<Acc>& s, std::uint64_t mult, std::initializer_list<std::uint64_t> dens,
       const wide::UInt<Acc + 128>& extra_den = wide::UInt<Acc + 128>(1u)) noexcept {
  if (s.overflow)
    return std::unexpected(error::overflow);
  auto r = make_ratio(wide::Int<Acc + 128>(wide::UInt<Acc + 128>(s.sum)), mult, dens);
  if (r && mul_overflow(r->den, extra_den, r->den))
    return std::unexpected(error::overflow);
  return r;
}

// The Modified Total construction on one series v[0 .. len) (phase for mtotvar, frequency
// for htotvar): the sum over segments of the 6m squared, scaled, averaged second
// differences. L is h1 h2. The caller divides by 6m (m L)^2 and the rest.
template <std::size_t Acc, class Series>
constexpr void modified_total_sum(const Series& v, std::uint64_t len, std::uint64_t m,
                                  sum_of_squares<Acc>& out) noexcept {
  using T = wide::Int<256>;
  const std::uint64_t n3 = 3 * m;
  const std::uint64_t h1 = n3 / 2;
  const std::uint64_t h2 = n3 - h1;
  const T L(h1 * h2);
  for (std::uint64_t s = 0; s + n3 <= len; ++s) {
    // Values relative to the segment's first sample (constants cancel in second
    // differences, even of the reflected sequence), scaled by L, slope removed:
    //   X[k] = L (v[s+k] - v[s]) - (S2 - S1) k
    const T base = v(s);
    T s1, s2;
    for (std::uint64_t k = 0; k < h1; ++k)
      s1 += v(s + k) - base;
    for (std::uint64_t k = h2; k < n3; ++k)
      s2 += v(s + k) - base;
    const T slope = s2 - s1;
    auto X = [&](std::uint64_t k) { return L * (v(s + k) - base) - slope * T(k); };
    // The 9m extension: reversed, as is, reversed.
    auto xs = [&](std::uint64_t t) {
      if (t < n3)
        return X(n3 - 1 - t);
      if (t < 2 * n3)
        return X(t - n3);
      return X(3 * n3 - 1 - t);
    };
    auto a = [&](std::uint64_t t) { return xs(t + 2 * m) - xs(t + m) * T(2) + xs(t); };
    // Z_j = sum_{k<m} a(j + k), j = 0 .. 6m-1, slid in O(1) per j.
    T z;
    for (std::uint64_t k = 0; k < m; ++k)
      z += a(k);
    for (std::uint64_t j = 0;; ++j) {
      out.add(z);
      if (j + 1 == 2 * n3)
        break;
      z += a(j + m) - a(j);
    }
  }
}

} // namespace detail

template <std::size_t Acc = 512>
constexpr result<ratio<Acc + 128>> avar(std::span<const std::int64_t> x, std::uint64_t m,
                                        std::uint64_t tau0) noexcept {
  if (m == 0)
    return std::unexpected(error::invalid_m);
  // m > size first: 2m and 3m then cannot wrap (review M3T-3).
  if (m > x.size() || x.size() < 2 * m + 1)
    return std::unexpected(error::too_few_samples);
  detail::sum_of_squares<Acc> s;
  using T = wide::Int<128>;
  for (std::uint64_t i = 2 * m; i < x.size(); ++i)
    s.add(T(x[i]) - T(x[i - m]) * T(2) + T(x[i - 2 * m]));
  return detail::finish(s, 1, {2, m, m, tau0, tau0, x.size() - 2 * m});
}

template <std::size_t Acc = 512>
constexpr result<ratio<Acc + 128>> hvar(std::span<const std::int64_t> x, std::uint64_t m,
                                        std::uint64_t tau0) noexcept {
  if (m == 0)
    return std::unexpected(error::invalid_m);
  if (m > x.size() || x.size() < 3 * m + 1)
    return std::unexpected(error::too_few_samples);
  detail::sum_of_squares<Acc> s;
  using T = wide::Int<128>;
  for (std::uint64_t i = 3 * m; i < x.size(); ++i)
    s.add(T(x[i]) - T(3) * T(x[i - m]) + T(3) * T(x[i - 2 * m]) - T(x[i - 3 * m]));
  return detail::finish(s, 1, {6, m, m, tau0, tau0, x.size() - 3 * m});
}

template <std::size_t Acc = 512>
constexpr result<ratio<Acc + 128>> totvar(std::span<const std::int64_t> x, std::uint64_t m,
                                          std::uint64_t tau0) noexcept {
  const std::uint64_t n = x.size();
  if (m == 0)
    return std::unexpected(error::invalid_m);
  if (n < 3 || m > n - 1)
    return std::unexpected(error::too_few_samples);
  using T = wide::Int<128>;
  // x* over [-(n-2), 2n-3]: odd reflection about each end.
  auto xs = [&](std::int64_t i) -> T {
    if (i < 0)
      return T(x[0]) * T(2) - T(x[static_cast<std::size_t>(-i)]);
    const auto u = static_cast<std::uint64_t>(i);
    if (u >= n)
      return T(x[n - 1]) * T(2) - T(x[2 * (n - 1) - u]);
    return T(x[u]);
  };
  detail::sum_of_squares<Acc> s;
  const auto mi = static_cast<std::int64_t>(m);
  for (std::int64_t i = 1; i <= static_cast<std::int64_t>(n) - 2; ++i)
    s.add(xs(i - mi) - xs(i) * T(2) + xs(i + mi));
  return detail::finish(s, 1, {2, m, m, tau0, tau0, n - 2});
}

template <std::size_t Acc = 512>
constexpr result<ratio<Acc + 128>> mtotvar(std::span<const std::int64_t> x, std::uint64_t m,
                                           std::uint64_t tau0) noexcept {
  if (m == 0)
    return std::unexpected(error::invalid_m);
  if (m > x.size() || x.size() < 3 * m)
    return std::unexpected(error::too_few_samples);
  detail::sum_of_squares<Acc> s;
  detail::modified_total_sum([&](std::uint64_t k) { return wide::Int<256>(x[k]); }, x.size(), m, s);
  const std::uint64_t h1 = 3 * m / 2, h2 = 3 * m - 3 * m / 2;
  // sum / (12 m^5 L^2 tau0^2 (N - 3m + 1))
  return detail::finish(s, 1,
                        {12, m, m, m, m, m, h1, h1, h2, h2, tau0, tau0, x.size() - 3 * m + 1});
}

// In phase units squared.
template <std::size_t Acc = 512>
constexpr result<ratio<Acc + 128>> ttotvar(std::span<const std::int64_t> x,
                                           std::uint64_t m) noexcept {
  if (m == 0)
    return std::unexpected(error::invalid_m);
  if (m > x.size() || x.size() < 3 * m)
    return std::unexpected(error::too_few_samples);
  detail::sum_of_squares<Acc> s;
  detail::modified_total_sum([&](std::uint64_t k) { return wide::Int<256>(x[k]); }, x.size(), m, s);
  const std::uint64_t h1 = 3 * m / 2, h2 = 3 * m - 3 * m / 2;
  // m^2 tau0^2 / 3 times mtotvar: sum / (36 m^3 L^2 (N - 3m + 1))
  return detail::finish(s, 1, {36, m, m, m, h1, h1, h2, h2, x.size() - 3 * m + 1});
}

template <std::size_t Acc = 512>
constexpr result<ratio<Acc + 128>> htotvar(std::span<const std::int64_t> x, std::uint64_t m,
                                           std::uint64_t tau0) noexcept {
  if (m == 0)
    return std::unexpected(error::invalid_m);
  if (m == 1)
    return hvar<Acc>(x, 1, tau0);
  if (m > x.size() || x.size() < 3 * m + 1)
    return std::unexpected(error::too_few_samples);
  detail::sum_of_squares<Acc> s;
  // y[k] tau0 = x[k+1] - x[k]; the tau0 goes into the denominator.
  detail::modified_total_sum(
      [&](std::uint64_t k) { return wide::Int<256>(x[k + 1]) - wide::Int<256>(x[k]); },
      x.size() - 1, m, s);
  const std::uint64_t h1 = 3 * m / 2, h2 = 3 * m - 3 * m / 2;
  // sum / (6m * 6 (Ny - 3m + 1) * (m L tau0)^2) = sum / (36 m^3 L^2 tau0^2 (Ny - 3m + 1))
  return detail::finish(s, 1, {36, m, m, m, h1, h1, h2, h2, tau0, tau0, x.size() - 1 - 3 * m + 1});
}

// Bias of the Total estimators against the variance they extend, for power-law noise of
// frequency exponent alpha (NIST SP 1065 5.2.11 and 5.2.12): an estimate divided by the
// factor is unbiased. 0 where SP 1065 gives no factor. Checked against simulation
// (`confidence_test`, "Total estimators' bias"), not only transcribed.
//
// E[TOTVAR] = AVAR (1 - a tau / T), T = N tau0 the record length: a = 0 for white FM,
// 1 / (3 ln 2) for flicker FM, 3/4 for random-walk FM; TOTVAR is not defined for PM noise.
constexpr double totvar_bias(std::size_t n_points, std::size_t m, int alpha) noexcept {
  if (n_points == 0 || m == 0 || m >= n_points)
    return 0.0;
  const double t = static_cast<double>(m) / static_cast<double>(n_points);
  switch (alpha) {
  case 0:
    return 1.0;
  case -1:
    return 1.0 - 0.48089834696298783 * t; // 1 / (3 ln 2)
  case -2:
    return 1.0 - 0.75 * t;
  default:
    return 0.0;
  }
}

// Bias of MTOTVAR (and TTOTVAR) against MVAR (TVAR) at the same m, E[MTOT] / E[MVAR], for
// power-law noise of frequency exponent alpha (2 to -2): divide an estimate by it to
// compare it with MVAR. Each segment of 3m samples is detrended and extended on its own,
// so the factor does not depend on N. It is computed exactly from the estimators'
// quadratic forms (tests/edf_reference.py --bias, decision 0048): the values for
// m <= 16, past that a fit by the parity of m within 3e-5 (to m = 257). The limits at
// large m are 0.9953 (white PM), 0.8510 (flicker PM), 0.7705 (white FM), 0.7176
// (flicker FM) and 0.6787 (random-walk FM); at m = 1 the factor is exactly 1/2. (NIST SP
// 1065's recalled constants, 1/1.06 to 1/1.31, are up to 12% from these.) 0 outside.
constexpr double mtotvar_bias(std::size_t m, int alpha) noexcept {
  if (m == 0 || alpha > 2 || alpha < -2)
    return 0.0;
  // [2 - alpha][m - 1]
  constexpr double exact[5][16] = {
      {0.500000, 0.997942, 0.937531, 0.996013, 0.972639, 0.995605, 0.982751, 0.995459, 0.987104,
       0.995390, 0.989405, 0.995353, 0.990785, 0.995330, 0.991687, 0.995316},
      {0.500000, 0.898683, 0.852607, 0.870612, 0.857604, 0.861825, 0.856148, 0.857912, 0.854841,
       0.855839, 0.853941, 0.854595, 0.853316, 0.853786, 0.852870, 0.853228},
      {0.500000, 0.814403, 0.781111, 0.783671, 0.776538, 0.776584, 0.773929, 0.773977, 0.772670,
       0.772748, 0.771991, 0.772074, 0.771586, 0.771665, 0.771328, 0.771399},
      {0.500000, 0.744642, 0.725257, 0.724444, 0.720926, 0.720619, 0.719355, 0.719296, 0.718669,
       0.718680, 0.718315, 0.718347, 0.718111, 0.718147, 0.717983, 0.718017},
      {0.500000, 0.686626, 0.681418, 0.681195, 0.679975, 0.679873, 0.679400, 0.679387, 0.679147,
       0.679158, 0.679016, 0.679032, 0.678940, 0.678956, 0.678891, 0.678907},
  };
  // [2 - alpha]: b, then c1, c2 for even m, then c1, c2 for odd m: b + c1 / m + c2 / m^2.
  constexpr double tail[5][5] = {
      {0.9952674, 6.5527816e-06, 0.012231733, -0.024127679, -0.4436889},
      {0.85094415, 0.009509723, 0.44310261, 0.0097111916, 0.30273707},
      {0.77052352, 0.00010027849, 0.22256605, 0.00017033369, 0.17937535},
      {0.71758318, 0.00039003618, 0.10468713, 0.00039472538, 0.083925746},
      {0.67874446, 9.1893633e-06, 0.041466036, 1.0909711e-05, 0.032937849},
  };
  const auto a = static_cast<std::size_t>(2 - alpha);
  if (m <= 16)
    return exact[a][m - 1];
  const double mm = static_cast<double>(m);
  const double* c = tail[a];
  return m % 2 == 0 ? c[0] + (c[1] + c[2] / mm) / mm : c[0] + (c[3] + c[4] / mm) / mm;
}

// Bias of HTOTVAR against HVAR at the same m, for alpha 0 to -4. HTOT is MTOT's
// construction on the frequency record, whose noise is the phase's with alpha + 2, so the
// factor is mtotvar_bias(m, alpha + 2); at m = 1 HTOTVAR is HVAR (1).
constexpr double htotvar_bias(std::size_t m, int alpha) noexcept {
  if (m == 0 || alpha > 0 || alpha < -4)
    return 0.0;
  return m == 1 ? 1.0 : mtotvar_bias(m, alpha + 2);
}

} // namespace vtr::stability
