// tan, asin and acos of `double`; fmath.hpp includes this file at its end.
//
// tan is within 1 unit in the last place of the exact value, asin and acos within 1.3. Each is
// a quotient of a sine and a cosine, both in double-double; asin and acos take its atan.
// NaN for an infinite angle, and outside -1 to 1. The sign of zero is kept.
#pragma once

#include <vtr/fmath/fmath.hpp>

namespace vtr::fmath {

namespace detail {

// a / b as a double-double; b.hi is not 0.
constexpr dd divide(dd a, dd b) noexcept {
  const double quotient = a.hi / b.hi;
  const dd product = two_prod(quotient, b.hi);
  const double rest = ((a.hi - product.hi) - product.lo) + (a.lo - quotient * b.lo);
  return fast_two_sum(quotient, rest / b.hi);
}

// sin_kernel's and cos_kernel's results before their last rounding.
constexpr dd sin_sum(dd r) noexcept {
  const double z = r.hi * r.hi;
  double p = 0.0;
  for (int i = 10; i >= 0; --i)
    p = p * z + sin_coefficients.c[i];
  return fast_two_sum(r.hi, r.hi * z * p + r.lo * (1.0 - 0.5 * z));
}
constexpr dd cos_sum(dd r) noexcept {
  const dd z = two_prod(r.hi, r.hi);
  double p = 0.0;
  for (int i = 10; i >= 0; --i)
    p = p * z.hi + cos_coefficients.c[i];
  const double hz = 0.5 * z.hi;
  const double w = 1.0 - hz;
  return fast_two_sum(w, ((1.0 - w) - hz) + (z.hi * z.hi * p - 0.5 * z.lo - r.hi * r.lo));
}

// sqrt(1 - x^2) for |x| < 1.
constexpr dd other_side(double x) noexcept {
  const dd square = two_prod(x, x);
  const dd rest = two_sum(1.0, -square.hi);
  const dd both = fast_two_sum(rest.hi, rest.lo - square.lo);
  const double root = sqrt(both.hi);
  const dd again = two_prod(root, root);
  return fast_two_sum(root, (((both.hi - again.hi) - again.lo) + both.lo) / (2.0 * root));
}

// The angle of the point (x, y), both positive.
constexpr dd angle(dd y, dd x) noexcept {
  const dd slope = divide(y, x);
  // atan of the sum, by its derivative at slope.hi.
  return {atan(slope.hi), slope.lo / (1.0 + slope.hi * slope.hi)};
}

} // namespace detail

[[nodiscard]] constexpr double tan(double angle) noexcept {
  if (!isfinite(angle))
    return nan;
  if (fabs(angle) < 0x1p-27)
    return angle; // angle^3 / 3 is below half an ulp
  detail::dd rest{};
  const bool odd = (detail::reduce_pio2(angle, rest) & 1) != 0;
  const detail::dd sine = detail::sin_sum(rest), cosine = detail::cos_sum(rest);
  return odd ? -detail::divide(cosine, sine).hi : detail::divide(sine, cosine).hi;
}

[[nodiscard]] constexpr double asin(double value) noexcept {
  const double size = fabs(value);
  if (!(size <= 1.0))
    return nan;
  if (size < 0x1p-27)
    return value;
  if (size == 1.0)
    return copysign(detail::pio2_hi, value);
  const detail::dd found = detail::angle({size, 0.0}, detail::other_side(size));
  return copysign(found.hi + found.lo, value);
}

[[nodiscard]] constexpr double acos(double value) noexcept {
  const double size = fabs(value);
  if (!(size <= 1.0))
    return nan;
  if (size == 1.0)
    return value > 0 ? 0.0 : detail::pi_hi;
  if (size < 0x1p-57)
    return detail::pio2_hi;
  const detail::dd found = detail::angle(detail::other_side(size), {size, 0.0});
  if (value > 0)
    return found.hi + found.lo;
  return detail::pi_hi - (found.hi - (detail::pi_lo - found.lo));
}

} // namespace vtr::fmath
