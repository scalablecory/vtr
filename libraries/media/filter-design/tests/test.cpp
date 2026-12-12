#include <complex>
#include <limits>
#include <vtr/filter_design/design.hpp>
#include <vtr/testing/testing.hpp>
using namespace vtr::filter_design;
TEST_CASE("filter-design: bilinear agrees with independent analog transfer") {
  for (double rate : {10000., 11111.25, 48000., 192000.}) {
    auto c = bilinear({0, .01, .0001}, {1, .1, .00001}, rate);
    REQUIRE(c);
    for (long double phase : {.001L, .1L, 1.L, 2.9L}) {
      const auto q = std::exp(std::complex<long double>(0, -phase));
      const auto s = (2.L * rate) * (1.L - q) / (1.L + q);
      const auto expected = (.01L * s + .0001L * s * s) / (1.L + .1L * s + .00001L * s * s);
      const long double b0 = c->b0, b1 = c->b1, b2 = c->b2, a1 = c->a1, a2 = c->a2;
      const auto actual = (b0 + b1 * q + b2 * q * q) / (1.L + a1 * q + a2 * q * q);
      // A normalized denominator nearly cancels at low frequency. Bound stored
      // coefficient error by its evaluation condition, not a uniform 1e-10
      // promise (the 192 kHz/.001-rad case measures about 1.62e-10 relative).
      const auto condition =
          (std::abs(b0) + std::abs(b1) + std::abs(b2)) / std::abs(b0 + b1 * q + b2 * q * q) +
          (1 + std::abs(a1) + std::abs(a2)) / std::abs(1.L + a1 * q + a2 * q * q);
      const auto relative = std::abs(actual - expected) / std::abs(expected);
      CHECK(relative < 16 * std::numeric_limits<double>::epsilon() * condition);
      CHECK(relative < 1e-8L);
    }
  }
  CHECK(!bilinear({1, 0, 0}, {0, 0, 0}, 48000));
  CHECK(!bilinear({1, 0, 1}, {1, 1, 0}, 48000, true));
}
TEST_CASE("filter-design: positive cubic factors preserve all polynomial coefficients") {
  for (double a : {.00001, .01, 1.})
    for (double b : {.00002, .02, 2.})
      for (double c : {.00003, .03, 3.}) {
        const double u = a + b + c, v = a * b + a * c + b * c, w = a * b * c;
        auto f = factor_cubic(u, v, w);
        REQUIRE(f);
        CHECK(std::abs(f->first + f->linear - u) < 1e-10 * u);
        CHECK(std::abs(f->first * f->linear + f->quadratic - v) < 1e-10 * v);
        CHECK(std::abs(f->first * f->quadratic - w) < 1e-10 * w);
      }
  REQUIRE(factor_cubic(1, 1, .5)); // one real pole and a complex conjugate pair
  CHECK(!factor_cubic(1, 1, 1));
  CHECK(!factor_cubic(-1, 1, .1));
  CHECK(!factor_cubic(std::numeric_limits<double>::infinity(), 1, .1));
}
TEST_CASE("filter-design: peaking center gain unity endpoints and invalid controls") {
  for (double gain : {-24., 0., 24.}) {
    auto c = peaking(48000, 1000, .707, gain);
    REQUIRE(c);
    const auto q = std::exp(std::complex<long double>(0, -2 * std::acos(-1.L) * 1000 / 48000));
    const long double b0 = c->b0, b1 = c->b1, b2 = c->b2, a1 = c->a1, a2 = c->a2;
    const auto y = (b0 + b1 * q + b2 * q * q) / (1.L + a1 * q + a2 * q * q);
    CHECK(std::abs(std::abs(y) - std::pow(10.L, gain / 20)) < 1e-11L);
    CHECK(std::abs((c->b0 + c->b1 + c->b2) / (1 + c->a1 + c->a2) - 1) < 1e-11);
  }
  CHECK(!peaking(48000, 24000, 1, 3));
  CHECK(!peaking(48000, 0, 1, 3));
  CHECK(!peaking(48000, 1000, 0, 3));
}
