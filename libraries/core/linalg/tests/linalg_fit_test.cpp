// The fits of fit.hpp: against exact fractions of whole numbers, and what each says of points
// that have no fit.
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <random>
#include <span>
#include <vector>
#include <vtr/linalg/fit.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::linalg;

namespace {
constexpr double no_number = std::numeric_limits<double>::quiet_NaN();
constexpr double inf = std::numeric_limits<double>::infinity();

bool near(double got, double want, double relative = 1e-12) {
  return std::fabs(got - want) <= relative * std::fmax(1.0, std::fabs(want));
}

const vector<5> readings{{84213, 95541, 107094, 129870, 175790}};
const vector<5> grams{{0, 100, 200, 400, 800}};
const vector<5> celsius{{0, 5, 10, 15, 21}};

// The best line through whole points, as fractions without rounding.
struct whole_line {
  double slope, offset, miss;
};
whole_line exact_line(const std::vector<double>& inputs, const std::vector<double>& results) {
  const auto n = static_cast<std::int64_t>(inputs.size());
  std::int64_t x = 0, y = 0, xx = 0, xy = 0, yy = 0;
  for (std::size_t i = 0; i < inputs.size(); ++i) {
    const auto a = static_cast<std::int64_t>(inputs[i]), b = static_cast<std::int64_t>(results[i]);
    x += a;
    y += b;
    xx += a * a;
    xy += a * b;
    yy += b * b;
  }
  const std::int64_t spread = n * xx - x * x, both = n * xy - x * y, tall = n * yy - y * y;
  const double squares = static_cast<double>(spread * tall - both * both) /
                         (static_cast<double>(n) * static_cast<double>(spread));
  return {static_cast<double>(both) / static_cast<double>(spread),
          static_cast<double>(y * xx - x * xy) / static_cast<double>(spread),
          std::sqrt(squares / static_cast<double>(n - 2))};
}
} // namespace

TEST_CASE("linalg fit: a line is the exact best one of 2000 sets of whole points") {
  std::mt19937_64 random(20261225);
  for (int round = 0; round < 2000; ++round) {
    const std::size_t count = 3 + random() % 10;
    std::vector<double> inputs(count), results(count);
    for (std::size_t i = 0; i < count; ++i) {
      inputs[i] = static_cast<double>(random() % 401) - 200.0;
      results[i] = static_cast<double>(random() % 401) - 200.0;
    }
    inputs[1] = inputs[0] + 1.0; // not all at one place
    const auto line = fit_line(inputs, results);
    REQUIRE(line.has_value());
    const whole_line want = exact_line(inputs, results);
    CHECK(near(line->slope(), want.slope, 1e-11));
    CHECK(near(line->offset(), want.offset, 1e-11));
    CHECK(near(line->typical_miss(), want.miss, 1e-11));
    CHECK(near((*line)(17.0), want.slope * 17.0 + want.offset, 1e-11));
  }
}

TEST_CASE("linalg fit: a curve and a mixture of inputs that the points follow are found") {
  const vector<6> inputs{{3, -1, 0, 1, 2, 5}};
  vector<6> results, other{{1, 4, 1, 5, 9, 2}}, mixed;
  for (std::size_t i = 0; i < 6; ++i) {
    const double x = inputs[i];
    results[i] = 7 - 2 * x + 0.5 * x * x + 4 * x * x * x;
    mixed[i] = 10 + 3 * x - 6 * other[i];
  }
  const auto curve = fit_polynomial<3>(inputs, results, {.typical_miss_below = 1e-9});
  REQUIRE(curve.has_value());
  CHECK(near(curve->coefficient(0), 7));
  CHECK(near(curve->coefficient(1), -2));
  CHECK(near(curve->coefficient(2), 0.5));
  CHECK(near(curve->coefficient(3), 4));
  CHECK(near((*curve)(10), 4037));
  const auto plane = fit_linear({inputs, other}, mixed, {.typical_miss_below = 1e-9});
  REQUIRE(plane.has_value());
  CHECK(near(plane->offset(), 10));
  CHECK(near(plane->coefficient(0), 3));
  CHECK(near(plane->coefficient(1), -6));
  CHECK(near((*plane)(2, 0.5), 13));
}

TEST_CASE("linalg fit: points far from 0 keep their digits") {
  // Milliseconds since 1970, a point each second, and 1.5 for each second.
  line_fitter line;
  polynomial_fitter<2> curve;
  linear_fitter<2> plane;
  const double start = 1.78e12;
  for (int i = 0; i < 50; ++i) {
    const double at = start + 1000.0 * i;
    line.add(at, 20.0 + 1.5 * i);
    curve.add(at, 20.0 + 1.5 * i + 0.25 * i * i);
    plane.add({at, start - 10.0 * i * i}, 20.0 + 1.5 * i + 2.0 * i * i);
  }
  CHECK(near((*line.fit())(start + 60000.0), 110.0));
  CHECK(near(line.fit()->slope(), 0.0015));
  CHECK(line.fit()->typical_miss() < 1e-12);
  CHECK(near((*curve.fit())(start + 60000.0), 1010.0, 1e-10));
  CHECK(near((*plane.fit())(start + 60000.0, start - 36000.0), 7310.0, 1e-10));
}

TEST_CASE("linalg fit: a weight of 4 is four points, and one of 0 is none") {
  const auto same = [](const auto& a, const auto& b) {
    return near(a(100000), b(100000), 1e-10) && near(a.typical_miss(), b.typical_miss(), 1e-10);
  };
  line_fitter line_4, line_1;
  polynomial_fitter<2> curve_4, curve_1;
  linear_fitter<2> plane_4, plane_1;
  line_4.add(no_number, 1, 0); // also the first point, whatever it is
  curve_4.add(1, inf, 0);
  plane_4.add({no_number, no_number}, no_number, 0);
  for (std::size_t i = 0; i < 5; ++i) {
    line_4.add(readings[i], grams[i], i == 3 ? 4 : 1);
    curve_4.add(readings[i], grams[i], i == 3 ? 4 : 1);
    plane_4.add({readings[i], celsius[i]}, grams[i], i == 3 ? 4 : 1);
    for (int times = 0; times < (i == 3 ? 4 : 1); ++times) {
      line_1.add(readings[i], grams[i]);
      curve_1.add(readings[i], grams[i]);
      plane_1.add({readings[i], celsius[i]}, grams[i]);
    }
  }
  CHECK(same(*line_4.fit(), *line_1.fit()));
  CHECK(same(*curve_4.fit(), *curve_1.fit()));
  CHECK(near((*plane_4.fit())(100000, 7), (*plane_1.fit())(100000, 7), 1e-10));
  CHECK(near(plane_4.fit()->typical_miss(), plane_1.fit()->typical_miss(), 1e-10));
}

TEST_CASE("linalg fit: a weight that is no weight leaves no fit") {
  for (const double weight : {-1.0, -1e-300, no_number, inf, -inf}) {
    const vector<5> weights{{1, 1, weight, 1, 1}};
    CHECK(!fit_line(readings, grams, weights));
    CHECK(!fit_polynomial<2>(readings, grams, weights));
    CHECK(!fit_linear({readings, celsius}, grams, weights));
  }
}

TEST_CASE("linalg fit: there is no fit when the points do not determine it") {
  const std::vector<double> none, one{1}, two{1, 2}, same{4, 4, 4}, rising{1, 2, 3};
  CHECK(!fit_line(none, none));
  CHECK(!fit_line(one, one));
  CHECK(fit_line(two, two).has_value());
  CHECK(!fit_line(same, rising));
  CHECK(!fit_polynomial<2>(two, two));
  CHECK(fit_polynomial<2>(rising, rising).has_value());
  CHECK(!fit_polynomial<2>(std::vector<double>{1, 2, 1, 2}, std::vector<double>{1, 2, 3, 4}));
  // The second input is the first in another unit; and one that never moves.
  CHECK(!fit_linear({readings, 0.001 * readings}, grams));
  CHECK(!fit_linear({readings, vector<5>{{7, 7, 7, 7, 7}}}, grams));
  // A unit does not decide: the same inputs, both very small.
  CHECK(fit_linear({1e-150 * readings, 1e-160 * celsius}, grams).has_value());
}

TEST_CASE("linalg fit: there is no fit for what is not finite, or becomes too large") {
  for (const double bad : {no_number, inf, -inf})
    for (std::size_t at = 0; at < 5; ++at) {
      vector<5> broken = grams;
      broken[at] = bad;
      CHECK(!fit_line(broken, grams));
      CHECK(!fit_line(readings, broken));
      CHECK(!fit_polynomial<2>(broken, grams));
      CHECK(!fit_linear({readings, broken}, grams));
    }
  const vector<3> steps{{0, 1, 2}};
  CHECK(!fit_line(steps, vector<3>{{-1.7e308, 1.7e308, 0}}));     // their difference
  CHECK(!fit_line(1e-200 * steps, vector<3>{{0, 1e200, 2e200}})); // the slope
  // Squares of these would be too large, or 0; the fit has none.
  CHECK(near((*fit_line(1e200 * steps, 1e200 * steps))(3e200) / 1e200, 3));
  CHECK(near((*fit_line(1e-200 * steps, 1e-200 * steps))(3e-200) / 1e-200, 3));
  const vector<3> uneven{{0, 1e-180, 1}}; // nor has the quotient of two steps
  const auto still = fit_line(uneven, uneven);
  REQUIRE(still.has_value());
  CHECK(near(still->slope(), 1));
}

TEST_CASE("linalg fit: a limit refuses a fit that misses its points by so much") {
  const double miss = fit_line(readings, grams)->typical_miss();
  CHECK(miss > 0.6);
  CHECK(miss < 0.7);
  CHECK(fit_line(readings, grams, {.typical_miss_below = 1.001 * miss}).has_value());
  CHECK(!fit_line(readings, grams, {.typical_miss_below = miss}));
  const double curved = fit_polynomial<2>(readings, grams)->typical_miss();
  CHECK(fit_polynomial<2>(readings, grams, {.typical_miss_below = 1.001 * curved}).has_value());
  CHECK(!fit_polynomial<2>(readings, grams, {.typical_miss_below = curved}));
  const double both = fit_linear({readings, celsius}, grams)->typical_miss();
  CHECK(fit_linear({readings, celsius}, grams, {.typical_miss_below = 1.001 * both}).has_value());
  CHECK(!fit_linear({readings, celsius}, grams, {.typical_miss_below = both}));
  CHECK(!fit_line(readings, grams, {.typical_miss_below = no_number}));
}

TEST_CASE("linalg fit: as many points as unknowns say nothing about the miss") {
  const vector<2> two{{1, 2}};
  CHECK_EQ(fit_line(two, two)->typical_miss(), inf);
  CHECK(!fit_line(two, two, {.typical_miss_below = 1e300}));
  CHECK_EQ(fit_line(two, two, {.through_zero = true})->typical_miss(), 0.0); // one unknown less
  // No weight makes two points say more; nor do more points that weigh less than two.
  CHECK_EQ(fit_line(two, two, 4.0 * two)->typical_miss(), inf);
  CHECK_EQ(fit_line(readings, grams, vector<5>{{0.4, 0.4, 0.4, 0.4, 0.4}})->typical_miss(), inf);
  CHECK(fit_line(readings, grams, vector<5>{{0.5, 0.5, 0.5, 0.5, 0.5}})->typical_miss() < 1.8);
}

TEST_CASE("linalg fit: through zero there is no offset") {
  const vector<3> inputs{{1, 2, 3}}, results{{3, 5, 7}};
  const auto line = fit_line(inputs, results, {.through_zero = true});
  CHECK_EQ(line->offset(), 0.0);
  CHECK(near(line->slope(), 34.0 / 14.0));                  // sum of x y over sum of x x
  CHECK(near(line->typical_miss(), std::sqrt(3.0 / 14.0))); // 83 - 34^2 / 14, over 2
  const auto curve = fit_polynomial<2>(inputs, results, {.through_zero = true});
  CHECK_EQ(curve->coefficient(0), 0.0);
  CHECK_EQ((*curve)(0), 0.0);
  const auto plane = fit_linear({inputs, vector<3>{{1, 0, 0}}}, results, {.through_zero = true});
  CHECK_EQ(plane->offset(), 0.0);
  CHECK(near(plane->coefficient(0), 31.0 / 13.0));
  CHECK(near(plane->coefficient(1), 3 - 31.0 / 13.0));
  CHECK(fit_line(vector<1>{{2}}, vector<1>{{8}}, {.through_zero = true})->slope() == 4.0);
}

TEST_CASE("linalg fit: spans and vectors, with weights or without, give the same fit") {
  const std::span<const double> x = readings.a, warmth = celsius.a, y = grams.a;
  const vector<5> weights{{1, 2, 3, 0.5, 2}};
  const std::span<const double> w = weights.a;
  CHECK_EQ((*fit_line(x, y))(1e5), (*fit_line(readings, grams))(1e5));
  CHECK_EQ((*fit_line(x, y, w))(1e5), (*fit_line(readings, grams, weights))(1e5));
  CHECK((*fit_line(x, y, w))(1e5) != (*fit_line(x, y))(1e5));
  CHECK_EQ((*fit_polynomial<2>(x, y))(1e5), (*fit_polynomial<2>(readings, grams))(1e5));
  CHECK_EQ((*fit_polynomial<2>(x, y, w))(1e5), (*fit_polynomial<2>(readings, grams, weights))(1e5));
  CHECK((*fit_polynomial<2>(x, y, w))(1e5) != (*fit_polynomial<2>(x, y))(1e5));
  const auto plain = fit_linear({readings, celsius}, grams);
  const auto weighted = fit_linear({readings, celsius}, grams, weights);
  CHECK_EQ((*fit_linear({x, warmth}, y))(1e5, 3), (*plain)(1e5, 3));
  CHECK_EQ((*fit_linear({x, warmth}, y, w))(1e5, 3), (*weighted)(1e5, 3));
  CHECK((*weighted)(1e5, 3) != (*plain)(1e5, 3));
}

TEST_CASE("linalg fit: a fitter can be asked at any time, and goes on") {
  line_fitter points({.typical_miss_below = 2});
  std::array<bool, 5> fits{};
  for (std::size_t i = 0; i < 5; ++i) {
    points.add(readings[i], grams[i]);
    fits[i] = points.fit().has_value();
  }
  CHECK(fits == (std::array<bool, 5>{false, false, true, true, true}));
  CHECK_EQ((*points.fit())(104310), (*fit_line(readings, grams))(104310));
}

TEST_CASE("linalg fit: a table of the compiler holds the fit that the program finds") {
  static constexpr auto table = fit_line(vector<4>{{1, 2, 3, 5}}, vector<4>{{2, 4, 7, 9}});
  const vector<4> x{{1, 2, 3, 5}}, y{{2, 4, 7, 9}};
  CHECK_EQ((*table)(4), (*fit_line(x, y))(4));
  static constexpr auto curve = fit_polynomial<2>(vector<3>{{1, 2, 3}}, vector<3>{{1, 4, 9}});
  CHECK(near((*curve)(9), 81));
  static constexpr auto plane =
      fit_linear({vector<3>{{1, 0, 0}}, vector<3>{{0, 1, 0}}}, vector<3>{{3, 4, 1}});
  CHECK(near((*plane)(1, 1), 6));
}

TEST_CASE("linalg fit: lists of different lengths panic") {
  const std::vector<double> three{1, 2, 3}, four{1, 2, 3, 4};
  CHECK(vtr::testing::panics([&] { (void)fit_line(three, four); }));
  CHECK(vtr::testing::panics([&] { (void)fit_line(four, three); }));
  CHECK(vtr::testing::panics([&] { (void)fit_line(three, three, four); }));
  CHECK(vtr::testing::panics([&] { (void)fit_line(four, four, three); }));
  CHECK(vtr::testing::panics([&] { (void)fit_linear({three, four}, three); }));
  CHECK(vtr::testing::panics([&] { (void)fit_linear({four, three}, three); }));
}

TEST_CASE("linalg fit: a coefficient that is not there panics") {
  const auto curve = fit_polynomial<2>(readings, grams);
  const auto plane = fit_linear({readings, celsius}, grams);
  CHECK(vtr::testing::panics([&] { (void)curve->coefficient(3); }));
  CHECK(vtr::testing::panics([&] { (void)plane->coefficient(2); }));
}

TEST_CASE("linalg: nnls says whether its answer is the only one") {
  const vector<3> b{{1, 2, 3}};
  const auto unique = nnls(matrix<3, 2>{{1, 0, 1, 1, 1, 2}}, b);
  CHECK(unique.full_rank);
  // The first column cannot help, and is still independent of the second.
  const auto pinned = nnls(matrix<3, 2>{{-1, 1, -1, 2, 0, 3}}, b);
  CHECK_EQ(pinned.x[0], 0.0);
  CHECK(pinned.full_rank);
  const auto twice = nnls(matrix<3, 2>{{1, 2, 2, 4, 3, 6}}, b); // the second is twice the first
  CHECK(twice.converged);
  CHECK(!twice.full_rank);
  CHECK(!nnls(matrix<1, 2>{{1, 1}}, vector<1>{{1}}).full_rank); // more unknowns than rows
  CHECK(!nnls(matrix<3, 2>{{1, 0, 1, 1, 1, no_number}}, b).full_rank);
}
