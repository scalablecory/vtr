// The filters that people ask for by name (decision 0247 item 8), as sections that
// `signal-filter` runs:
//
//   const auto hum = notch(48000, {.hz = 50, .q = 10});
//   const auto steep = butterworth_high_pass<4>(48000, 30);  // two sections
//
// The formulas are those of the W3C Audio EQ Cookbook (Robert Bristow-Johnson), with 1 -
// cos w and 1 + cos w taken from the half angle, so that a deep pitch at a high rate keeps
// its digits. The pitch that is named is exact at every sample rate. Near half of the rate
// the curve is narrower than the analog one's, which has no end there.
//
// Pure functions: no state, no allocation, nothing thrown. Errors: `invalid_parameter` for
// a pitch not between 0 and half of the rate, a `q` not above 0 or a `db` beyond 120 either
// way; `unrepresentable` when rounding leaves a filter that grows without end.
#pragma once
#include <array>
#include <cstddef>
#include <expected>
#include <vtr/filter_design/design.hpp>

namespace vtr::filter_design {
// Where a filter acts, and how sharply: a larger `q` is a narrower one. The default is the
// flattest low-pass or high-pass, a Butterworth.
struct cut {
  double hz = 0;
  double q = fmath::sqrt(0.5);
};
// The same for a filter that raises by `db` decibels, or lowers when it is negative.
struct boost {
  double hz = 0;
  double q = fmath::sqrt(0.5);
  double db = 0;
};

// Keeps what is below the pitch. At the pitch it is `q` times as loud as before.
std::expected<section, error> low_pass(double rate, cut) noexcept;
// Keeps what is above the pitch. At the pitch it is `q` times as loud as before.
std::expected<section, error> high_pass(double rate, cut) noexcept;
// Keeps the pitch as it is, and less of all else; 3 dB less at a width of hz / q.
std::expected<section, error> band_pass(double rate, cut) noexcept;
// Takes the pitch away and keeps the rest; 3 dB less at a width of hz / q.
std::expected<section, error> notch(double rate, cut) noexcept;
// Changes what is below the pitch by `db`; at the pitch it is half of that.
std::expected<section, error> low_shelf(double rate, boost) noexcept;
// Changes what is above the pitch by `db`; at the pitch it is half of that.
std::expected<section, error> high_shelf(double rate, boost) noexcept;
// Changes the pitch by `db`, and what is around it by less.
inline std::expected<section, error> peaking(double rate, boost how) noexcept {
  return peaking(rate, how.hz, how.q, how.db);
}

// Steeper: 6 dB for each octave and order, and 3 dB less at the pitch. The sections run
// one after the other, in any order.
template <unsigned Order>
  requires(Order >= 2 && Order <= 16 && Order % 2 == 0)
std::expected<std::array<section, Order / 2>, error> butterworth_low_pass(double rate,
                                                                          double hz) noexcept;
template <unsigned Order>
  requires(Order >= 2 && Order <= 16 && Order % 2 == 0)
std::expected<std::array<section, Order / 2>, error> butterworth_high_pass(double rate,
                                                                           double hz) noexcept;

// A pitch that an analog filter and its digital copy have in common.
struct keep {
  double hz;
};
// The bilinear transform of an analog filter (see the other `bilinear`), told which pitch
// to keep: there the two do exactly the same, where they would otherwise differ the more,
// the nearer the pitch is to half of the rate.
inline std::expected<section, error> bilinear(std::array<double, 3> over,
                                              std::array<double, 3> under, double rate, keep pitch,
                                              bool first_order = false) noexcept {
  if (!fmath::isfinite(rate) || !(pitch.hz > 0 && pitch.hz < rate * .5))
    return std::unexpected(error::invalid_parameter);
  const double half = fmath::pi * (pitch.hz / rate);
  return bilinear(over, under, fmath::pi * pitch.hz * fmath::cos(half) / fmath::sin(half),
                  first_order);
}

namespace detail {
// What every formula of the cookbook starts from.
struct angle {
  double cosine, alpha;
  double less, more; // 1 - cosine and 1 + cosine
};
inline std::expected<angle, error> angle_of(double rate, double hz, double sharp) noexcept {
  if (!fmath::isfinite(rate) || !fmath::isfinite(sharp) || !(hz > 0 && hz < rate * .5 && sharp > 0))
    return std::unexpected(error::invalid_parameter);
  const double half = fmath::pi * (hz / rate), s = fmath::sin(half), c = fmath::cos(half);
  return angle{
      .cosine = fmath::cos(2 * half), .alpha = s * c / sharp, .less = 2 * s * s, .more = 2 * c * c};
}
// Divided by a0, and checked.
inline std::expected<section, error> finished(double b0, double b1, double b2, double a0, double a1,
                                              double a2) noexcept {
  const section made{b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
  if (!signal_filter::validate(made))
    return std::unexpected(error::unrepresentable);
  return made;
}
// A shelf below the pitch for `side` 1, above it for -1.
inline std::expected<section, error> shelf(double rate, boost how, double side) noexcept {
  const auto w = angle_of(rate, how.hz, how.q);
  if (!w || !(fmath::fabs(how.db) <= 120))
    return std::unexpected(error::invalid_parameter);
  const double size = fmath::pow(10, how.db / 40), root = 2 * fmath::sqrt(size) * w->alpha;
  // (size + 1) -+ (size - 1) cos w, written with what is left of 1 at the pitch's end.
  const double low = side > 0 ? w->less : w->more, high = side > 0 ? w->more : w->less;
  const double near = size * low + high; // (size + 1) - side (size - 1) cosine
  const double far = low + size * high;  // (size + 1) + side (size - 1) cosine
  const double cosine = side * w->cosine;
  return finished(size * (near + root), side * 2 * size * ((size - 1) - (size + 1) * cosine),
                  size * (near - root), far + root, -side * 2 * ((size - 1) + (size + 1) * cosine),
                  far - root);
}
template <unsigned Order, class Make>
std::expected<std::array<section, Order / 2>, error> butterworth(double rate, double hz,
                                                                 Make make) noexcept {
  std::array<section, Order / 2> all;
  for (unsigned k = 0; k < Order / 2; ++k) {
    const double turn = fmath::pi * (2 * k + 1) / (2 * Order);
    const auto one = make(rate, cut{.hz = hz, .q = 1 / (2 * fmath::cos(turn))});
    if (!one)
      return std::unexpected(one.error());
    all[k] = *one;
  }
  return all;
}
} // namespace detail

inline std::expected<section, error> low_pass(double rate, cut how) noexcept {
  const auto w = detail::angle_of(rate, how.hz, how.q);
  if (!w)
    return std::unexpected(w.error());
  return detail::finished(w->less / 2, w->less, w->less / 2, 1 + w->alpha, -2 * w->cosine,
                          1 - w->alpha);
}
inline std::expected<section, error> high_pass(double rate, cut how) noexcept {
  const auto w = detail::angle_of(rate, how.hz, how.q);
  if (!w)
    return std::unexpected(w.error());
  return detail::finished(w->more / 2, -w->more, w->more / 2, 1 + w->alpha, -2 * w->cosine,
                          1 - w->alpha);
}
inline std::expected<section, error> band_pass(double rate, cut how) noexcept {
  const auto w = detail::angle_of(rate, how.hz, how.q);
  if (!w)
    return std::unexpected(w.error());
  return detail::finished(w->alpha, 0, -w->alpha, 1 + w->alpha, -2 * w->cosine, 1 - w->alpha);
}
inline std::expected<section, error> notch(double rate, cut how) noexcept {
  const auto w = detail::angle_of(rate, how.hz, how.q);
  if (!w)
    return std::unexpected(w.error());
  return detail::finished(1, -2 * w->cosine, 1, 1 + w->alpha, -2 * w->cosine, 1 - w->alpha);
}
inline std::expected<section, error> low_shelf(double rate, boost how) noexcept {
  return detail::shelf(rate, how, 1);
}
inline std::expected<section, error> high_shelf(double rate, boost how) noexcept {
  return detail::shelf(rate, how, -1);
}
template <unsigned Order>
  requires(Order >= 2 && Order <= 16 && Order % 2 == 0)
std::expected<std::array<section, Order / 2>, error> butterworth_low_pass(double rate,
                                                                          double hz) noexcept {
  return detail::butterworth<Order>(rate, hz, low_pass);
}
template <unsigned Order>
  requires(Order >= 2 && Order <= 16 && Order % 2 == 0)
std::expected<std::array<section, Order / 2>, error> butterworth_high_pass(double rate,
                                                                           double hz) noexcept {
  return detail::butterworth<Order>(rate, hz, high_pass);
}
} // namespace vtr::filter_design
