#pragma once
#include <array>
#include <expected>
#include <vtr/fmath/fmath.hpp>
#include <vtr/signal_filter/section.hpp>

namespace vtr::filter_design {
using section = signal_filter::section_coefficients;
enum class error { invalid_parameter, unrepresentable };
// Ascending powers of s. Caller chooses the actual transform rate (no prewarp).
inline std::expected<section, error> bilinear(std::array<double, 3> b, std::array<double, 3> a,
                                              double rate, bool first_order = false) noexcept {
  if (!fmath::isfinite(rate) || rate <= 0)
    return std::unexpected(error::invalid_parameter);
  for (double x : b)
    if (!fmath::isfinite(x))
      return std::unexpected(error::invalid_parameter);
  for (double x : a)
    if (!fmath::isfinite(x))
      return std::unexpected(error::invalid_parameter);
  if (first_order && (a[2] != 0 || b[2] != 0))
    return std::unexpected(error::invalid_parameter);
  const double k = 2 * rate;
  const double aa = a[0] + k * a[1] + (first_order ? 0 : k * k * a[2]);
  if (!fmath::isfinite(aa) || aa == 0)
    return std::unexpected(error::unrepresentable);
  section c;
  c.b0 = (b[0] + k * b[1] + (first_order ? 0 : k * k * b[2])) / aa;
  c.b1 = (first_order ? b[0] - k * b[1] : 2 * (b[0] - k * k * b[2])) / aa;
  c.a1 = (first_order ? a[0] - k * a[1] : 2 * (a[0] - k * k * a[2])) / aa;
  c.b2 = first_order ? 0 : (b[0] - k * b[1] + k * k * b[2]) / aa;
  c.a2 = first_order ? 0 : (a[0] - k * a[1] + k * k * a[2]) / aa;
  if (!signal_filter::validate(c))
    return std::unexpected(error::unrepresentable);
  return c;
}
struct cubic_factors {
  double first, linear, quadratic;
};
// Factor 1+u*s+v*s^2+w*s^3 into (1+first*s)*(1+linear*s+quadratic*s^2).
// Positive, strictly Hurwitz coefficients only. Bounded bisection isolates a
// positive time constant; product-based deflation avoids subtracting slow poles.
inline std::expected<cubic_factors, error> factor_cubic(double u, double v, double w) noexcept {
  if (!fmath::isfinite(u) || !fmath::isfinite(v) || !fmath::isfinite(w) ||
      !(u > 0 && v > 0 && w > 0) || !fmath::isfinite(u * v) || !(u * v > w))
    return std::unexpected(error::invalid_parameter);
  const auto value = [&](double t) { return ((t - u) * t + v) * t - w; };
  double low = 0, high = u;
  const double disc = u * u - 3 * v;
  if (disc > 0 && fmath::isfinite(disc)) {
    const double turning = (u + fmath::sqrt(disc)) / 3;
    if (value(turning) <= 0)
      low = turning;
  }
  if (!fmath::isfinite(value(high)) || !(value(high) > 0))
    return std::unexpected(error::unrepresentable);
  for (unsigned i = 0; i < 128; ++i) {
    const double mid = low + (high - low) * .5;
    if (mid == low || mid == high)
      break;
    if (value(mid) > 0)
      high = mid;
    else
      low = mid;
  }
  const double t = low + (high - low) * .5, q = w / t, l = (v - q) / t;
  if (!(t > 0 && q > 0 && l > 0) || !fmath::isfinite(q) || !fmath::isfinite(l))
    return std::unexpected(error::unrepresentable);
  // Reject a loss of precision rather than silently changing the polynomial.
  if (fmath::fabs((t + l) - u) > 1e-10 * u || fmath::fabs((t * l + q) - v) > 1e-10 * v)
    return std::unexpected(error::unrepresentable);
  return cubic_factors{t, l, q};
}
// RBJ/W3C peaking EQ with Q definition; validated stored binary64 coefficients.
inline std::expected<section, error> peaking(double rate, double frequency, double q,
                                             double db) noexcept {
  if (!fmath::isfinite(rate) || !fmath::isfinite(frequency) || !fmath::isfinite(q) ||
      !fmath::isfinite(db) || !(rate > 0 && frequency > 0 && frequency < rate * .5 && q > 0) ||
      fmath::fabs(db) > 120)
    return std::unexpected(error::invalid_parameter);
  const double w = 2 * fmath::pi * (frequency / rate), alpha = fmath::sin(w) / (2 * q);
  const double amplitude = fmath::pow(10, db / 40), cosine = fmath::cos(w),
               norm = 1 + alpha / amplitude;
  section c{(1 + alpha * amplitude) / norm, -2 * cosine / norm, (1 - alpha * amplitude) / norm,
            -2 * cosine / norm, (1 - alpha / amplitude) / norm};
  if (!signal_filter::validate(c))
    return std::unexpected(error::unrepresentable);
  return c;
}
} // namespace vtr::filter_design
