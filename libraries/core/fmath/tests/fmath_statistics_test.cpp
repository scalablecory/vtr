// statistics.hpp against exact probabilities: the chi-squared distribution with an even number of
// degrees of freedom is a finite sum, and Wilson's interval is where a normal test of the share
// changes its mind.
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>
#include <vtr/fmath/statistics.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using vtr::fmath::chi2_test;
using vtr::fmath::compare_shares;
using vtr::fmath::normal_cdf;
using vtr::fmath::share_interval;

namespace {

constexpr double inf = std::numeric_limits<double>::infinity();
constexpr double no_number = std::numeric_limits<double>::quiet_NaN();

bool near(double got, double want, double off = 1e-13) {
  const bool ok = std::fabs(got - want) <= off * std::fabs(want);
  if (!ok)
    std::printf("  got %.17g, want %.17g\n", got, want);
  return ok;
}

// P(chi-squared with an even number of degrees >= x), as Poisson's sum.
double exact_tail(double x, int degrees) {
  long double term = 1, sum = 1;
  for (int k = 1; k < degrees / 2; ++k)
    sum += term *= static_cast<long double>(x) / 2 / k;
  return static_cast<double>(sum * std::exp(-static_cast<long double>(x) / 2));
}

} // namespace

TEST_CASE("fmath: chi2_test tells a fair die from a loaded one") {
  constexpr std::array<int, 6> red{93, 109, 98, 104, 88, 108};
  constexpr auto fair = chi2_test(red); // also by the compiler
  static_assert(fair.has_value());
  CHECK_EQ(fair->degrees, 5);
  CHECK(near(fair->least_expected, 100));
  CHECK(near(fair->statistic, 3.58)); // (49 + 81 + 4 + 16 + 144 + 64) / 100
  CHECK(near(fair->p_value, vtr::fmath::chi2_sf(3.58, 5)));
  const auto loaded = chi2_test(std::vector<unsigned>{79, 92, 101, 97, 88, 143});
  REQUIRE(loaded.has_value());
  CHECK(loaded->p_value > 0.00013);
  CHECK(loaded->p_value < 0.00014);
  // Five counts leave four degrees, for which there is a closed form.
  const auto five = chi2_test(std::array<float, 5>{12, 20, 9, 14, 25});
  REQUIRE(five.has_value());
  CHECK(near(five->statistic, (16 + 16 + 49 + 4 + 81) / 16.0));
  CHECK(near(five->p_value, exact_tail(166 / 16.0, 4)));
}

TEST_CASE("fmath: chi2_test takes proportions in any unit") {
  const int peas[] = {315, 101, 108, 32}; // Mendel's, of 556
  const auto ratio = chi2_test(peas, {9, 3, 3, 1});
  const auto percent = chi2_test(peas, std::array{56.25, 18.75, 18.75, 6.25});
  REQUIRE(ratio.has_value());
  REQUIRE(percent.has_value());
  CHECK(near(ratio->least_expected, 34.75));
  const double statistic = (2.25 * 2.25) / 312.75 + (3.25 * 3.25) / 104.25 +
                           (3.75 * 3.75) / 104.25 + (2.75 * 2.75) / 34.75;
  CHECK(near(ratio->statistic, statistic));
  CHECK(near(percent->statistic, statistic));
  CHECK_EQ(ratio->degrees, 3);
  const std::vector<int> two{30, 10};
  CHECK(
      near(chi2_test(two, std::span<const int>(two))->p_value, 1)); // as expected, to the last one
}

TEST_CASE("fmath: chi2_test takes one degree away for each fitted value") {
  const int goals[] = {20, 30, 25, 25};
  const auto known = chi2_test(goals, {25, 25, 25, 25});
  const auto fitted = chi2_test(goals, {25, 25, 25, 25}, {.fitted = 1});
  CHECK_EQ(known->degrees, 3);
  CHECK_EQ(fitted->degrees, 2);
  CHECK(near(fitted->statistic, 2));
  CHECK(near(fitted->p_value, std::exp(-1.0)));
  CHECK(chi2_test(goals, {25, 25, 25, 25}, {.fitted = 2}).has_value());
  CHECK(!chi2_test(goals, {25, 25, 25, 25}, {.fitted = 3}));
  CHECK(!chi2_test(goals, {25, 25, 25, 25}, {.fitted = 0x7fffffff}));
  CHECK(!chi2_test(goals, {25, 25, 25, 25}, {.fitted = -1}));
}

TEST_CASE("fmath: chi2_test has no answer where there is none") {
  CHECK(!chi2_test(std::vector<int>{}));
  CHECK(!chi2_test(std::vector<int>{7}));
  CHECK(!chi2_test(std::vector<int>{0, 0, 0}));
  CHECK(chi2_test(std::vector<int>{0, 0, 1}).has_value());
  CHECK(!chi2_test(std::vector<int>{5, -1, 5}));
  for (const double bad : {no_number, inf, -inf, -1e-300})
    for (std::size_t at = 0; at < 3; ++at) {
      std::vector<double> counts{5, 5, 5}, expected{1, 1, 1};
      counts[at] = bad;
      CHECK(!chi2_test(counts));
      CHECK(!chi2_test(counts, expected));
      expected[at] = bad;
      CHECK(!chi2_test(std::vector<int>{5, 5, 5}, expected));
    }
  CHECK(!chi2_test(std::vector<int>{5, 5}, {1, 0}));
  CHECK(!chi2_test(std::vector<double>{1e308, 1e308}));                 // their sum
  CHECK(!chi2_test(std::vector<double>{1, 1}, {1e308, 1e308}));         // the other sum
  CHECK(!chi2_test(std::vector<double>{1, 1}, {1e-300, 1e300}));        // the statistic
  CHECK(!chi2_test(std::vector<double>{1e-200, 1e-200}, {1e-200, 1.})); // an expected count of 0
}

TEST_CASE("fmath: chi2_test refuses lists of different lengths") {
  CHECK(vtr::testing::panics(
      [] { static_cast<void>(chi2_test(std::vector<int>{1, 2, 3}, std::vector<int>{1, 2})); }));
  CHECK(vtr::testing::panics(
      [] { static_cast<void>(chi2_test(std::vector<int>{1, 2}, {1, 1, 1})); }));
}

TEST_CASE("fmath: share_interval ends where a test of the share changes its mind") {
  for (const double confidence : {0.5, 0.95, 0.99, 0.9999})
    for (const double asked : {1.0, 3.0, 100.0, 12345.0})
      for (int part = 0; part <= 10; ++part) {
        const double yes = std::floor(asked * part / 10);
        const auto range = share_interval(yes, asked, confidence);
        REQUIRE(range.has_value());
        CHECK(range->from >= 0);
        CHECK(range->to <= 1);
        CHECK(range->from <= yes / asked);
        CHECK(range->to >= yes / asked);
        // At both ends the share seen is exactly this many standard deviations away.
        const double z = -vtr::fmath::normal_quantile((1 - confidence) / 2);
        for (const double end : {range->from, range->to}) {
          if (end == yes / asked) { // only for none, or all
            CHECK(yes == 0 || yes == asked);
            continue;
          }
          const double away = std::fabs(yes / asked - end);
          CHECK(near(away / std::sqrt(end * (1 - end) / asked), z, 1e-10));
        }
      }
}

TEST_CASE("fmath: share_interval says what polls of each size can") {
  constexpr auto hundred = share_interval(52, 100); // by the compiler
  static_assert(hundred.has_value());
  CHECK(near(hundred->from, 0.4231658, 1e-6));
  CHECK(near(hundred->to, 0.6153545, 1e-6));
  CHECK_EQ(share_interval(0, 20)->from, 0.0);
  CHECK_EQ(share_interval(20, 20)->to, 1.0);
  CHECK(share_interval(20, 20)->from < 0.85);
  const auto rare = share_interval(3, 1e15); // no digits lost next to 0
  CHECK(near(rare->from, 1.0203e-15, 1e-3));
  // With nearly no confidence the two ends come from two roundings of one number.
  int turned = 0;
  for (int asked = 1; asked < 200; ++asked)
    for (int yes = 0; yes <= asked; ++yes) {
      const auto unsure = share_interval(yes, asked, 1e-20);
      turned += unsure->to < unsure->from ? 1 : 0;
    }
  CHECK_EQ(turned, 0);
  CHECK(share_interval(9e307, 1.7e308).has_value());
  // A confidence that a double cannot tell from 0 leaves only the share itself.
  for (const double yes : {0.0, 4.0, 10.0}) {
    const auto none = share_interval(yes, 10, 1e-17);
    CHECK_EQ(none->from, yes / 10);
    CHECK_EQ(none->to, yes / 10);
  }
}

TEST_CASE("fmath: compare_shares tells whether two groups differ") {
  // The normal test of two shares: z^2 = (0.61 - 0.52)^2 / (0.565 * 0.435 * 2 / 100).
  const auto near_each_other = compare_shares(52, 100, 61, 100);
  CHECK(near(near_each_other->statistic, 0.0081 / 0.0049155, 1e-12));
  CHECK_EQ(near_each_other->degrees, 1);
  CHECK(
      near(near_each_other->p_value, 2 * normal_cdf(-vtr::fmath::sqrt(0.0081 / 0.0049155)), 1e-10));
  CHECK(near(near_each_other->least_expected, 43.5, 1e-12));
  CHECK(compare_shares(520, 1000, 610, 1000)->p_value < 0.0001);
  // Groups of different sizes, in either order, and with the same share.
  const auto one = compare_shares(5, 40, 30, 100), other = compare_shares(30, 100, 5, 40);
  CHECK(near(one->statistic, 14.0 / 3, 1e-12)); // 25/10 + 25/30 + 25/25 + 25/75
  CHECK(near(one->p_value, other->p_value, 1e-12));
  CHECK(compare_shares(10, 20, 50, 100)->p_value > 0.999);
  // Counting who said no gives the same answer, also when nearly everybody said yes.
  const auto rare = compare_shares(20, 1e15, 45, 1e15);
  const auto usual = compare_shares(1e15 - 20, 1e15, 1e15 - 45, 1e15);
  CHECK(near(usual->p_value, rare->p_value, 1e-12));
}

TEST_CASE("fmath: compare_shares has no answer where there is none") {
  CHECK(!compare_shares(0, 10, 0, 20)); // nobody said yes
  CHECK(!compare_shares(10, 10, 20, 20));
  CHECK(!compare_shares(0, 0, 5, 10));
  CHECK(!compare_shares(5, 10, 0, 0));
  CHECK(!compare_shares(11, 10, 5, 10));
  CHECK(!compare_shares(5, 10, 11, 10));
  CHECK(!compare_shares(-1, 10, 5, 10));
  CHECK(!compare_shares(5, inf, 5, 10));
  CHECK(!compare_shares(5, 10, no_number, 10));
}

TEST_CASE("fmath: share_interval has no answer where there is none") {
  CHECK(!share_interval(0, 0));
  CHECK(!share_interval(-1, 10));
  CHECK(!share_interval(11, 10));
  CHECK(!share_interval(5, inf));
  CHECK(!share_interval(inf, inf));
  CHECK(!share_interval(no_number, 10));
  CHECK(!share_interval(5, no_number));
  for (const double confidence : {0.0, 1.0, -0.5, 95.0, no_number})
    CHECK(!share_interval(5, 10, confidence));
}
