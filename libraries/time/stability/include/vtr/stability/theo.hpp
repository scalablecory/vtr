// Theo1, TheoBR and TheoH (Howe and Peppler 2003; Howe and Tasset 2004; NIST SP 1065
// 5.2.15 to 5.2.17): estimators that reach averaging times up to 75% of the record
// length, where the Allan variance has too few degrees of freedom.
//
//   theo1(m)    m even, 2 <= m <= N - 1 (SP 1065 recommends m >= 10); tau = 0.75 m tau0
//     Theo1 = 1 / (0.75 (N - m) (m tau0)^2) *
//             sum_{i<N-m} sum_{d<m/2} [(x_i - x_{i-d+m/2}) + (x_{i+m} - x_{i+d+m/2})]^2
//                                     / (m/2 - d)
//   theobr(m)   Theo1 with its bias against AVAR removed (SP 1065 eq. 33):
//     TheoBR = Theo1(m) * 1/(n+1) sum_{i=0}^{n} AVAR(9 + 3i) / Theo1(12 + 4i),
//     n = floor(N / 6) - 3, lowered by one when N is a multiple of 6: there the last
//     AVAR(9 + 3n) = AVAR(N / 2) has no terms (needs N >= 19)
//   theoh(4tau) the hybrid (SP 1065 eq. 34): AVAR(m) for tau = m tau0 <= k, TheoBR(m) for
//     tau = 0.75 m tau0 >= k (m even), with k = floor((N - 1) / 5) samples, the largest
//     tau within 20% of the record T = (N - 1) tau0. The argument is tau / tau0 times 4,
//     so both grids are addressable: 4m for AVAR, 3m for TheoBR.
//   SP 1065 prints Theo1's normalization without the 0.75; Howe and Peppler, allantools
//   and this code include it, which makes Theo1(m) equal AVAR(0.75 m) for white FM noise
//   (Table 2's bias of 1.00; the white-FM test checks it).
//
// Exactness: the inner sums are exact integers. Theo1 weights them by 1 / (m/2 - d):
// with D = lcm(1 .. m/2) below 2^128 (m up to about 176) the weighted sum is exact over
// D; beyond, each weighted term is rounded down at 2^-64 of a phase unit squared and
// estimate::exact is false. TheoBR's bias ratios are rational numbers of thousands of
// bits, so their mean is rounded down at 2^-64 (relative), and TheoBR is never exact.
// Cost: Theo1 is O(N m); TheoBR adds n + 1 Theo1 and AVAR computations of small m.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include <vtr/stability/ratio.hpp>
#include <vtr/stability/total.hpp>

namespace vtr::stability {

template <std::size_t W>
struct estimate {
  ratio<W> value;
  bool exact = true; // false when a step rounded (see the header)
};

namespace detail {

constexpr std::uint64_t gcd(std::uint64_t a, std::uint64_t b) noexcept {
  while (b) {
    const std::uint64_t t = a % b;
    a = b;
    b = t;
  }
  return a;
}

// lcm(1 .. h), or zero when it does not fit in 128 bits.
constexpr wide::UInt<128> lcm_upto(std::uint64_t h) noexcept {
  wide::UInt<128> l(1u);
  for (std::uint64_t k = 2; k <= h; ++k) {
    const std::uint64_t g = gcd(static_cast<std::uint64_t>((l % wide::UInt<128>(k)).low64()), k);
    if (mul_overflow(l, wide::UInt<128>(k / g), l))
      return {};
  }
  return l;
}

} // namespace detail

template <std::size_t Acc = 512>
constexpr result<estimate<Acc + 128>> theo1(std::span<const std::int64_t> x, std::uint64_t m,
                                            std::uint64_t tau0) noexcept {
  constexpr std::size_t R = Acc + 128;
  const std::uint64_t n = x.size();
  if (m < 2 || m % 2 != 0)
    return std::unexpected(error::invalid_m);
  if (m > n - 1 || n < 3)
    return std::unexpected(error::too_few_samples);
  const std::uint64_t h = m / 2;
  using T = wide::Int<128>;
  const wide::UInt<128> lcm = detail::lcm_upto(h);
  const bool exact = !lcm.is_zero();
  wide::UInt<Acc> total;
  for (std::uint64_t d = 0; d < h; ++d) {
    detail::sum_of_squares<Acc> s;
    for (std::uint64_t i = 0; i + m < n; ++i)
      s.add((T(x[i]) - T(x[i + h - d])) + (T(x[i + m]) - T(x[i + h + d])));
    if (s.overflow)
      return std::unexpected(error::overflow);
    wide::UInt<Acc> w;
    if (exact) {
      // S_d * (D / (h - d)), exact.
      if (mul_overflow(s.sum, wide::UInt<Acc>(lcm / wide::UInt<128>(h - d)), w))
        return std::unexpected(error::overflow);
    } else {
      // floor(S_d * 2^64 / (h - d)).
      if ((s.sum >> (Acc - 64)) != wide::UInt<Acc>(0u))
        return std::unexpected(error::overflow);
      w = (s.sum << 64) / wide::UInt<Acc>(h - d);
    }
    if (add_overflow(total, w, total))
      return std::unexpected(error::overflow);
  }
  // Theo1 = total / (scale * 0.75 (N - m) m^2 tau0^2) = 4 total / (3 scale (N - m) m^2 tau0^2)
  estimate<R> e;
  e.exact = exact;
  auto r = detail::make_ratio(wide::Int<R>(wide::UInt<R>(total)), 4, {3, n - m, m, m, tau0, tau0});
  if (!r)
    return std::unexpected(r.error());
  const wide::UInt<R> scale = exact ? wide::UInt<R>(lcm) : wide::UInt<R>(1u) << 64;
  if (mul_overflow(r->den, scale, r->den))
    return std::unexpected(error::overflow);
  e.value = *r;
  return e;
}

template <std::size_t Acc = 512>
constexpr result<estimate<Acc + 256>> theobr(std::span<const std::int64_t> x, std::uint64_t m,
                                             std::uint64_t tau0) noexcept {
  constexpr std::size_t R = Acc + 128;
  constexpr std::size_t B = 2 * R + 128; // a cross product of two ratios, plus 2^64
  const std::uint64_t n = x.size();
  if (n < 19)
    return std::unexpected(error::too_few_samples);
  // i <= floor(N/6) - 3, and AVAR(9 + 3i) needs N >= 2 (9 + 3i) + 1.
  const std::uint64_t last = n / 6 - 3 < (n - 19) / 6 ? n / 6 - 3 : (n - 19) / 6;
  const std::uint64_t terms = last + 1;
  auto base = theo1<Acc>(x, m, tau0);
  if (!base)
    return std::unexpected(base.error());
  // Mean of AVAR(9+3i) / Theo1(12+4i), as a fixed-point number with 64 fraction bits.
  wide::UInt<B> mean_sum;
  for (std::uint64_t i = 0; i < terms; ++i) {
    auto a = avar<Acc>(x, 9 + 3 * i, tau0);
    auto t = theo1<Acc>(x, 12 + 4 * i, tau0);
    if (!a)
      return std::unexpected(a.error());
    if (!t)
      return std::unexpected(t.error());
    if (t->value.num.is_zero())
      return std::unexpected(error::invalid_m); // a constant-frequency record: no bias ratio
    const wide::UInt<B> num = wide::UInt<B>(a->num.magnitude()) * wide::UInt<B>(t->value.den);
    const wide::UInt<B> den = wide::UInt<B>(a->den) * wide::UInt<B>(t->value.num.magnitude());
    if (add_overflow(mean_sum, (num << 64) / den, mean_sum))
      return std::unexpected(error::overflow);
  }
  if (mean_sum.bit_width() > 128)
    return std::unexpected(error::overflow);
  // TheoBR = Theo1 * mean_sum / (terms * 2^64)
  constexpr std::size_t O = Acc + 256;
  estimate<O> e;
  e.exact = false;
  if (mul_overflow(wide::Int<O>(base->value.num), wide::Int<O>(wide::UInt<O>(mean_sum)),
                   e.value.num))
    return std::unexpected(error::overflow);
  e.value.den = wide::UInt<O>(base->value.den);
  if (mul_overflow(e.value.den, wide::UInt<O>(terms) << 64, e.value.den))
    return std::unexpected(error::overflow);
  return e;
}

// The boundary k of TheoH in samples: AVAR below it, TheoBR from it.
constexpr std::uint64_t theoh_boundary(std::uint64_t n) noexcept { return (n - 1) / 5; }

// TheoH at tau = tau4 / 4 * tau0 (see the header).
template <std::size_t Acc = 512>
constexpr result<estimate<Acc + 256>> theoh(std::span<const std::int64_t> x, std::uint64_t tau4,
                                            std::uint64_t tau0) noexcept {
  constexpr std::size_t O = Acc + 256;
  if (x.size() < 2)
    return std::unexpected(error::too_few_samples);
  const std::uint64_t k = theoh_boundary(x.size());
  if (tau4 % 4 == 0 && tau4 / 4 >= 1 && tau4 / 4 <= k) {
    auto a = avar<Acc>(x, tau4 / 4, tau0);
    if (!a)
      return std::unexpected(a.error());
    return estimate<O>{ratio<O>{wide::Int<O>(a->num), wide::UInt<O>(a->den)}, true};
  }
  if (tau4 % 3 == 0 && (tau4 / 3) % 2 == 0 && tau4 >= 4 * k)
    return theobr<Acc>(x, tau4 / 3, tau0);
  return std::unexpected(error::invalid_m);
}

} // namespace vtr::stability
