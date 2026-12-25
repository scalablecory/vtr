// Answers to questions that counts raise: was it luck, how sure is a share, do two differ?
//
//   const auto fair = chi2_test(came_up);          // each number equally likely?
//   if (fair && fair->p_value < 0.01)
//     ... // 1 fair die in 100 is as uneven as this one
//   const auto tea = share_interval(52, 100);      // from 0.42 to 0.62
//
//   const auto two = compare_shares(52, 100, 61, 100); // two->p_value: 0.20
//
// Each gives an empty optional for a question that has no answer. No allocation. They
// calculate in `double`.
#pragma once

#include <concepts>
#include <cstddef>
#include <iterator>
#include <optional>
#include <type_traits>
#include <vtr/core/panic.hpp>
#include <vtr/fmath/fmath.hpp>

namespace vtr::fmath {

// Numbers in a row: an array, a std::array, a std::vector or a span of any type of number.
template <class Counts>
concept number_list = requires(const Counts& counts, std::size_t i) {
  requires std::is_arithmetic_v<std::remove_cvref_t<decltype(counts[i])>>;
  { std::size(counts) } -> std::convertible_to<std::size_t>;
};

// What chi2_test cannot see in the counts.
struct chi2_options {
  // How many values, such as an average, were taken from the same counts to calculate what is
  // expected. Each makes the counts agree a little better than they should.
  int fitted = 0;
};

// chi2_test's answer.
struct chi2_result {
  // How often luck alone is as uneven as these counts, or more so: from 0 to 1. Small means
  // that it was probably not luck.
  double p_value = 0.0;
  double statistic = 0.0; // the sum of (count - expected)^2 / expected
  int degrees = 0;        // of freedom: the counts, less one, less what was fitted
  // The smallest expected count. Below 5, p_value is only roughly right: count longer, or add the
  // rarest cases together.
  double least_expected = 0.0;
};

// Compares counts of things that happen independently with what is expected: all equally
// often, or in the proportions `expected`, in any unit ({9, 3, 3, 1}, or percentages).
//
// Nothing when there is no answer: fewer than two counts more than were fitted, a negative
// `fitted`, a count that is negative or a NaN, counts that are all 0, an expected value that is
// not above 0, or a sum too large for a double. Lists of different lengths panic.
template <number_list Counts>
[[nodiscard]] constexpr std::optional<chi2_result> chi2_test(const Counts& counts) noexcept;
template <number_list Counts, number_list Expected>
[[nodiscard]] constexpr std::optional<chi2_result>
chi2_test(const Counts& counts, const Expected& expected,
          const chi2_options& options = {}) noexcept;
// The same, for chi2_test(counts, {9, 3, 3, 1}).
template <number_list Counts, std::size_t N>
[[nodiscard]] constexpr std::optional<chi2_result>
chi2_test(const Counts& counts, const double (&expected)[N],
          const chi2_options& options = {}) noexcept;

// From 0 to 1, and from <= to.
struct share_range {
  double from = 0.0, to = 0.0;
};

// `yes` of `asked` people, picked at random, said yes: where the share among everybody lies.
// It is right for `confidence` of all such polls (0.95: for 19 of 20) on average over the
// possible shares, by Wilson's formula; for a share next to 0 or 1 it can be right less often.
//
// Nothing when nobody was asked, when `yes` is not between 0 and `asked`, when `confidence` is
// not between 0 and 1 (both excluded), or for a NaN or an infinity.
[[nodiscard]] constexpr std::optional<share_range>
share_interval(double yes, double asked, double confidence = 0.95) noexcept;

// Two groups, different people picked at random: do they differ, or was it luck? This is
// chi2_test on the four counts of who said yes and no; p_value is how often two groups that
// think alike come out as far apart as these, or further.
//
// Nothing when nobody was asked in a group, when all said yes or all said no in both, when a
// `yes` is not between 0 and its `asked`, or for a NaN or an infinity.
[[nodiscard]] constexpr std::optional<chi2_result> compare_shares(double first_yes,
                                                                  double first_asked,
                                                                  double second_yes,
                                                                  double second_asked) noexcept;

namespace detail {

// `expected(i)` is in any unit.
template <class Counts, class Expected>
constexpr std::optional<chi2_result> chi2_answer(const Counts& counts, std::size_t size,
                                                 Expected expected, int fitted) noexcept {
  if (fitted < 0 || size > 0x7fffffff || static_cast<int>(size) - 1 <= fitted)
    return std::nullopt;
  double counted = 0.0, weights = 0.0;
  for (std::size_t i = 0; i < size; ++i) {
    const auto count = static_cast<double>(counts[i]);
    if (!(count >= 0.0) || !(expected(i) > 0.0)) // a NaN is neither
      return std::nullopt;
    counted += count;
    weights += expected(i);
  }
  const double scale = counted / weights;
  if (!(scale > 0.0) || !isfinite(counted) || !isfinite(weights))
    return std::nullopt;
  chi2_result result{.degrees = static_cast<int>(size) - 1 - fitted, .least_expected = inf};
  for (std::size_t i = 0; i < size; ++i) {
    const double likely = expected(i) * scale;
    const double miss = static_cast<double>(counts[i]) - likely;
    result.statistic += miss / likely * miss;
    if (likely < result.least_expected)
      result.least_expected = likely;
  }
  if (!isfinite(result.statistic)) // too large, or `likely` came out as 0
    return std::nullopt;
  result.p_value = chi2_sf(result.statistic, result.degrees);
  return result;
}

// The lower end of Wilson's interval as a quotient without a difference, so that it is exactly
// 0 for 0. `z` is the normal distribution's quantile, at least 0.
constexpr double share_at_least(double yes, double asked, double z) noexcept {
  if (!(z > 0.0)) // the confidence is too small for a double to tell it from 0
    return yes / asked;
  const double no = asked - yes, half = z * z / 2;
  const double root = sqrt(yes * (no / asked) + half / 2);
  return yes / asked * (yes / (yes + half + z * root));
}

} // namespace detail

template <number_list Counts>
constexpr std::optional<chi2_result> chi2_test(const Counts& counts) noexcept {
  return detail::chi2_answer(counts, std::size(counts), [](std::size_t) { return 1.0; }, 0);
}

template <number_list Counts, number_list Expected>
constexpr std::optional<chi2_result> chi2_test(const Counts& counts, const Expected& expected,
                                               const chi2_options& options) noexcept {
  if (std::size(counts) != std::size(expected))
    vtr::panic("fmath: chi2_test's lists have different lengths");
  return detail::chi2_answer(
      counts, std::size(counts),
      [&expected](std::size_t i) { return static_cast<double>(expected[i]); }, options.fitted);
}

template <number_list Counts, std::size_t N>
constexpr std::optional<chi2_result> chi2_test(const Counts& counts, const double (&expected)[N],
                                               const chi2_options& options) noexcept {
  return chi2_test<Counts, double[N]>(counts, expected, options);
}

constexpr std::optional<share_range> share_interval(double yes, double asked,
                                                    double confidence) noexcept {
  if (!(yes >= 0.0) || !(yes <= asked) || !(asked > 0.0) || !isfinite(asked) ||
      !(confidence > 0.0) || !(confidence < 1.0))
    return std::nullopt;
  const double z = -normal_quantile((1.0 - confidence) / 2);
  const double from = detail::share_at_least(yes, asked, z);
  const double to = 1.0 - detail::share_at_least(asked - yes, asked, z);
  return share_range{from, to < from ? from : to}; // rounding, for a confidence near 0
}

constexpr std::optional<chi2_result> compare_shares(double first_yes, double first_asked,
                                                    double second_yes,
                                                    double second_asked) noexcept {
  const double yes = (first_yes + second_yes) / (first_asked + second_asked); // the share in both
  const double counts[] = {first_yes, first_asked - first_yes, second_yes,
                           second_asked - second_yes};
  const double no = (counts[1] + counts[3]) / (first_asked + second_asked); // exact near 0 too
  const double alike[] = {first_asked * yes, first_asked * no, second_asked * yes,
                          second_asked * no};
  return chi2_test(counts, alike, {.fitted = 2}); // the share, and how many were in one group
}

} // namespace vtr::fmath
