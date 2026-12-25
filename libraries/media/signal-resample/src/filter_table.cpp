// The resampler's filter, computed by the compiler: detail/filter.hpp says what it is.
#include <algorithm>
#include <numbers>
#include <utility>
#include <vtr/fmath/fmath.hpp>
#include <vtr/signal_resample/detail/filter.hpp>

namespace vtr::signal_resample {
namespace {
constexpr double beta = 14.6;      // of the Kaiser window
constexpr double cut = 1 - 0.0414; // the middle of the slope, as a part of half the lower rate

// The modified Bessel function of order 0, by its series: 40 terms for the window's middle.
constexpr double bessel(double x) {
  double sum = 1, term = 1;
  for (int k = 1; term > 1e-17 * sum; ++k) {
    term *= x / 2 / k * (x / 2 / k);
    sum += term;
  }
  return sum;
}
constexpr double middle = bessel(beta);

constexpr float weight(double x) { // `x` in samples of the lower rate
  const double part = x / static_cast<double>(detail::reach);
  if (part <= -1 || part >= 1)
    return 0;
  const double sinc =
      x == 0 ? cut : fmath::sin(std::numbers::pi * cut * x) / (std::numbers::pi * x);
  return static_cast<float>(sinc * bessel(beta * fmath::sqrt(1 - part * part)) / middle);
}

// Each row by itself: a compiler limits the work for one constant. The filter is the same to
// both sides, so the second half of the rows is the first one backwards.
template <int Place>
constexpr detail::filter_row row = [] {
  constexpr int places = static_cast<int>(detail::places);
  detail::filter_row made{};
  if constexpr (2 * Place > places) {
    std::ranges::reverse_copy(row<places - Place>, made.begin());
  } else {
    for (int i = 0; i < static_cast<int>(detail::taps); ++i)
      made[static_cast<std::size_t>(i)] =
          weight(i - (static_cast<int>(detail::reach) - 1) - static_cast<double>(Place) / places);
  }
  return made;
}();
template <int... Rows>
constexpr std::array<detail::filter_row, sizeof...(Rows)> all(std::integer_sequence<int, Rows...>) {
  return {row<Rows - 1>...};
}
} // namespace

alignas(
    64) constinit const std::array<detail::filter_row, detail::places + 3> resampler_filter_table =
    all(std::make_integer_sequence<int, static_cast<int>(detail::places) + 3>{});
} // namespace vtr::signal_resample
