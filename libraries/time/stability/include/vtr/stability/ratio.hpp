// Exact results: a variance (or codeviance) as an unreduced fraction of wide integers,
// with conversions to double and to deviations that need neither libm nor an FPU.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <initializer_list>

#include <vtr/wide/wide.hpp>

namespace vtr::stability {

enum class error : std::uint8_t {
  too_few_samples,   // not enough samples yet (or in the span) for this averaging factor
  invalid_m,         // averaging factor outside the estimator's domain
  overflow,          // an exact sum or product outgrew its width: widen the template
  history_too_small, // the history cannot hold the span this estimator reads
};

// What happened and what to look at, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::too_few_samples:
    return "too few measurements yet for an average over this time";
  case error::invalid_m:
    return "this average cannot be taken over so many measurements";
  case error::overflow:
    return "the measurements are too many or too large to add up exactly";
  case error::history_too_small:
    return "too few measurements are kept for an average over this time";
  }
  return "unknown error";
}

template <class T>
using result = std::expected<T, error>;

// num / den, den > 0. Not reduced. num is negative only for codeviances (GCODEV).
template <std::size_t W>
struct ratio {
  wide::Int<W> num;
  wide::UInt<W> den{1u};

  // Rounded to nearest within one unit in the last place.
  [[nodiscard]] constexpr double to_double() const noexcept {
    constexpr std::size_t B = 2 * W + 64;
    if (num.is_zero())
      return 0.0;
    wide::UInt<B> n(num.magnitude());
    wide::UInt<B> d(den);
    // Scale so the quotient has 64 to 65 significant bits, then round once.
    const int s = 64 + static_cast<int>(d.bit_width()) - static_cast<int>(n.bit_width());
    if (s >= 0)
      n <<= static_cast<std::size_t>(s);
    else
      d <<= static_cast<std::size_t>(-s);
    wide::UInt<B> q, r;
    divmod(n, d, q, r);
    if (!r.is_zero())
      q |= wide::UInt<B>(1u); // sticky: q has at least 64 bits, so bit 0 is below rounding
    const double v = wide::detail::scale2(q.to_double(), -s);
    return num.negative() ? -v : v;
  }

  // sqrt(|num / den|), with the sign of num (the GCODEV convention for a negative
  // codeviance). Floor of the exact root at 64 significant bits, then rounded to double.
  [[nodiscard]] constexpr double sqrt_to_double() const noexcept {
    constexpr std::size_t B = 2 * W + 192;
    if (num.is_zero())
      return 0.0;
    wide::UInt<B> n(num.magnitude());
    wide::UInt<B> d(den);
    // n * 4^k / d has about 128 bits, so its root has about 64.
    const int k = (128 + static_cast<int>(d.bit_width()) - static_cast<int>(n.bit_width())) / 2;
    if (k >= 0)
      n <<= static_cast<std::size_t>(2 * k);
    else
      d <<= static_cast<std::size_t>(-2 * k);
    const double v = wide::detail::scale2(wide::isqrt(n / d).to_double(), -k);
    return num.negative() ? -v : v;
  }

  // floor(sqrt(|num / den|) * scale): an exact fixed-point deviation, for example with
  // scale = 10^15 for ADEV in units of 1e-15. Fails when the scaled value outgrows W bits.
  [[nodiscard]] constexpr result<wide::UInt<W>>
  sqrt_scaled(const wide::UInt<W>& scale) const noexcept {
    constexpr std::size_t B = 3 * W; // num (W bits) times scale^2 (2W bits) fits
    const wide::UInt<B> p =
        wide::UInt<B>(num.magnitude()) * wide::UInt<B>(wide::mul_full(scale, scale));
    const auto root = wide::isqrt(p / wide::UInt<B>(den));
    if (root.bit_width() > W)
      return std::unexpected(error::overflow);
    return wide::UInt<W>(root);
  }
};

// Exact comparison of two values (cross-multiplied), of any widths.
template <std::size_t A, std::size_t B>
constexpr bool same_value(const ratio<A>& a, const ratio<B>& b) noexcept {
  constexpr std::size_t W = (A > B ? A : B) + 64; // room for a positive den as signed
  const wide::Int<W> an(a.num), bn(b.num);
  const wide::Int<W> ad(wide::UInt<W>(a.den)), bd(wide::UInt<W>(b.den));
  return wide::mul_full(an, bd) == wide::mul_full(bn, ad);
}

namespace detail {

// a * b with an overflow check, for building denominators.
template <std::size_t W>
constexpr bool mul_into(wide::UInt<W>& acc, std::uint64_t k) noexcept {
  return mul_overflow(acc, wide::UInt<W>(k), acc);
}

// Builds ratio{num * mult, prod(dens)} with every product checked.
template <std::size_t W>
constexpr result<ratio<W>> make_ratio(const wide::Int<W>& num, std::uint64_t mult,
                                      std::initializer_list<std::uint64_t> dens) noexcept {
  ratio<W> r;
  if (mul_overflow(num, wide::Int<W>(mult), r.num))
    return std::unexpected(error::overflow);
  r.den = wide::UInt<W>(1u);
  for (const std::uint64_t d : dens)
    if (mul_into(r.den, d))
      return std::unexpected(error::overflow);
  return r;
}

} // namespace detail

} // namespace vtr::stability
