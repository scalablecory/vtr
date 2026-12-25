// tan, asin and acos against the C library's `long double`.
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vtr/fmath/fmath.hpp>
#include <vtr/testing/testing.hpp>

namespace {

constexpr double infinite = std::numeric_limits<double>::infinity();
constexpr double no_number = std::numeric_limits<double>::quiet_NaN();

struct random_bits {
  std::uint64_t state;
  std::uint64_t next() noexcept {
    std::uint64_t z = (state += 0x9e3779b97f4a7c15u);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebu;
    return z ^ (z >> 31);
  }
  double unit() noexcept { return static_cast<double>(next() >> 11) * 0x1p-53; }
};

// Units in the last place of the double nearest to `exact`, against the exact value.
double error(double got, long double exact) {
  const auto nearest = static_cast<double>(exact);
  if (std::isnan(got) || std::isnan(nearest))
    return std::isnan(got) && std::isnan(nearest) ? 0 : infinite;
  if (std::signbit(got) != std::signbit(nearest))
    return infinite;
  if (got == nearest)
    return static_cast<double>(
        std::fabs(got - exact) /
        (nearest == 0 ? 0x1p-1074l : std::scalbn(1.0l, std::ilogb(nearest) - 52)));
  return static_cast<double>(std::fabs(got - exact) / std::scalbn(1.0l, std::ilogb(nearest) - 52));
}

} // namespace

TEST_CASE("fmath: tan is within 1 ulp for every finite angle") {
  random_bits bits{1};
  double worst = 0;
  for (int i = 0; i < 200000; ++i) {
    const double any = std::bit_cast<double>(bits.next());
    if (std::isfinite(any) && std::fabs(any) > 0x1p-1000)
      worst = std::max(worst, error(vtr::fmath::tan(any), std::tan(static_cast<long double>(any))));
    const double usual = (bits.unit() - 0.5) * 20;
    worst =
        std::max(worst, error(vtr::fmath::tan(usual), std::tan(static_cast<long double>(usual))));
  }
  // The doubles nearest to whole quarters, where tan is nearly 0 or very large.
  for (int k = 1; k < 100000; ++k) {
    const double angle = static_cast<double>(k * 1.57079632679489661923132169163975144l);
    worst =
        std::max(worst, error(vtr::fmath::tan(angle), std::tan(static_cast<long double>(angle))));
  }
  std::printf("  tan: %.4f ulp\n", worst);
  CHECK(worst < 1);
  CHECK(std::signbit(vtr::fmath::tan(-0.0)));
  CHECK_EQ(vtr::fmath::tan(0x1p-1074), 0x1p-1074);
  for (const double none : {infinite, -infinite, no_number})
    CHECK(std::isnan(vtr::fmath::tan(none)));
}

TEST_CASE("fmath: asin and acos are within 1.3 ulp from -1 to 1") {
  random_bits bits{2};
  double worst_asin = 0, worst_acos = 0;
  const auto compare = [&](double x) {
    const long double exact = x;
    worst_asin = std::max(worst_asin, error(vtr::fmath::asin(x), std::asin(exact)));
    worst_acos = std::max(worst_acos, error(vtr::fmath::acos(x), std::acos(exact)));
  };
  for (int i = 0; i < 200000; ++i) {
    compare(2 * bits.unit() - 1);
    const double small = std::ldexp(bits.unit(), -static_cast<int>(bits.next() % 60));
    compare(small);
    compare(-small);
    compare(1 - small); // next to the ends
    compare(small - 1);
  }
  for (const double x :
       {0.0, -0.0, 0.5, -0.5, 1.0, -1.0, 0x1.fffffffffffffp-1, -0x1.fffffffffffffp-1, 0x1p-27,
        0x1p-28, 0x1p-56, 0x1p-57, 0x1p-58, 0x1p-1000})
    compare(x);
  std::printf("  asin: %.4f ulp, acos: %.4f ulp\n", worst_asin, worst_acos);
  CHECK(worst_asin < 1.3);
  CHECK(worst_acos < 1.3);
  CHECK(!std::signbit(vtr::fmath::acos(1.0)));
  for (const double none :
       {0x1.0000000000001p0, -0x1.0000000000001p0, infinite, -infinite, no_number}) {
    CHECK(std::isnan(vtr::fmath::asin(none)));
    CHECK(std::isnan(vtr::fmath::acos(none)));
  }
}

TEST_CASE("fmath: tan, asin and acos in a constant have the bits of the program") {
  constexpr double angles[] = {0.3, 0.9, 1.6, 2.5, 100.0, 1e22};
  constexpr double sines[] = {-0.99, -0.3, 1e-9, 0.2, 0.71, 0.9999};
  constexpr double by_compiler[][6] = {
      {vtr::fmath::tan(0.3), vtr::fmath::tan(0.9), vtr::fmath::tan(1.6), vtr::fmath::tan(2.5),
       vtr::fmath::tan(100.0), vtr::fmath::tan(1e22)},
      {vtr::fmath::asin(-0.99), vtr::fmath::asin(-0.3), vtr::fmath::asin(1e-9),
       vtr::fmath::asin(0.2), vtr::fmath::asin(0.71), vtr::fmath::asin(0.9999)},
      {vtr::fmath::acos(-0.99), vtr::fmath::acos(-0.3), vtr::fmath::acos(1e-9),
       vtr::fmath::acos(0.2), vtr::fmath::acos(0.71), vtr::fmath::acos(0.9999)}};
  for (int i = 0; i < 6; ++i) {
    volatile const double angle = angles[i], sine = sines[i];
#if !defined(VTR_FMATH_CONTRACTED)
    CHECK_EQ(vtr::fmath::tan(angle), by_compiler[0][i]);
    CHECK_EQ(vtr::fmath::asin(sine), by_compiler[1][i]);
    CHECK_EQ(vtr::fmath::acos(sine), by_compiler[2][i]);
#else // the last digit may differ
    CHECK(error(vtr::fmath::tan(angle), by_compiler[0][i]) <= 2);
    CHECK(error(vtr::fmath::asin(sine), by_compiler[1][i]) <= 2);
    CHECK(error(vtr::fmath::acos(sine), by_compiler[2][i]) <= 2);
#endif
  }
}
