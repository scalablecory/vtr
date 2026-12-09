// Noise identification, EDF and confidence intervals, and the three-cornered hat, on
// simulated power-law noise (white PM, white FM, random-walk FM from sums of normal
// deviates; flicker FM from the clock simulator).
#include <cmath>
#include <cstdint>
#include <vector>

#include <vtr/stability/confidence.hpp>
#include <vtr/stability/total.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::stability;

namespace {
// Seeded normal deviates (splitmix64, Marsaglia polar). Local: clocksim's tests depend on
// stability, so stability's tests must not depend on clocksim.
struct normal_source {
  std::uint64_t s;
  explicit normal_source(std::uint64_t seed) : s(seed) {}
  double uniform() {
    std::uint64_t z = (s += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return static_cast<double>((z ^ (z >> 31)) >> 11) * 0x1p-53;
  }
  double normal() {
    for (;;) {
      const double u = 2 * uniform() - 1, v = 2 * uniform() - 1;
      const double q = u * u + v * v;
      if (q > 0 && q < 1)
        return u * std::sqrt(-2 * std::log(q) / q);
    }
  }
};
// Phase in units of 1e-15 (integers) for a power-law noise: alpha 2 (white PM), 0 (white
// FM: integrated white noise), -2 (random-walk FM: twice integrated).
std::vector<std::int64_t> series(int alpha, std::size_t n, std::uint64_t seed) {
  normal_source g(seed);
  std::vector<std::int64_t> x(n);
  double y = 0, p = 0;
  for (std::size_t i = 0; i < n; ++i) {
    const double w = g.normal() * 1e6;
    if (alpha == 2) {
      p = w;
    } else if (alpha == 0) {
      p += w;
    } else {
      y += w * 1e-3;
      p += y;
    }
    x[i] = static_cast<std::int64_t>(std::llround(p));
  }
  return x;
}
// Exact discrete flicker FM (Kasdin 1995): white noise through the fractional-integration
// filter h_k = h_{k-1} (1/2 + k - 1) / k gives 1/f frequency noise; summed to phase.
std::vector<std::int64_t> flicker_fm(std::size_t n, std::uint64_t seed) {
  normal_source g(seed);
  std::vector<double> h(n), w(n);
  h[0] = 1;
  for (std::size_t k = 1; k < n; ++k)
    h[k] = h[k - 1] * (0.5 + static_cast<double>(k) - 1) / static_cast<double>(k);
  for (auto& v : w)
    v = g.normal();
  std::vector<std::int64_t> x(n);
  double p = 0;
  for (std::size_t i = 0; i < n; ++i) {
    double y = 0;
    for (std::size_t k = 0; k <= i; ++k)
      y += h[k] * w[i - k];
    p += y * 1e6;
    x[i] = static_cast<std::int64_t>(std::llround(p));
  }
  return x;
}
double avar_d(const std::vector<std::int64_t>& x, std::uint64_t m) {
  return avar(x, m, 1)->to_double();
}
} // namespace

TEST_CASE("stability: lag-1 noise identification names white PM, white FM, RW FM, flicker FM") {
  std::vector<double> scratch(4096);
  for (std::uint64_t seed = 1; seed <= 5; ++seed) {
    for (const int alpha : {2, 0, -2}) {
      const auto x = series(alpha, 1 << 14, seed * 10 + static_cast<std::uint64_t>(alpha + 2));
      for (const std::size_t m : {1u, 4u, 16u}) {
        const auto id = identify_noise(x, m, scratch);
        REQUIRE(id.ok);
        CHECK_EQ(id.alpha, alpha);
      }
    }
    // Flicker lies between the integer types; on long records (m = 1, 8192 points) it is
    // named, on shorter ones (m = 4, 2048) its estimate stays within the flicker band.
    // (At m >= 16 the lag-1 estimate drifts steep and may round to random walk: the README
    // records it; the EDF chosen is then the smaller, the interval wider.)
    const auto f = flicker_fm(8192, seed);
    const auto id1 = identify_noise(f, 1, scratch);
    REQUIRE(id1.ok);
    CHECK_EQ(id1.alpha, -1);
    const auto id4 = identify_noise(f, 4, scratch);
    CHECK(id4.estimate > -1.75);
    CHECK(id4.estimate < -0.75);
  }
  const std::vector<std::int64_t> few(40);
  CHECK(!identify_noise(few, 2, scratch).ok);
}

TEST_CASE("stability: EDF formulas reduce to the textbook limits") {
  // White FM, m = 1: about 1.5 (N - 1) - 2 (N - 2) / N, times 4 / 9.
  CHECK(std::fabs(edf_avar(1001, 1, 0) - (1.5 * 1000 - 2.0 * 999 / 1001) * 4 / 9) < 1e-9);
  // More averaging, fewer degrees of freedom; RW FM has the fewest at large m.
  CHECK(edf_avar(1000, 10, 0) > edf_avar(1000, 100, 0));
  CHECK(edf_avar(1000, 100, -2) < edf_avar(1000, 100, 0));
  CHECK(edf_avar(10, 5, 0) == 0.0); // not enough points
  CHECK(edf_avar(1000, 10, 3) == 0.0);
  const auto ci = chi2_interval(1.0, 10.0, 0.05);
  CHECK(std::fabs(ci.low - 10 / 20.483177350807395) < 1e-12);
  CHECK(std::fabs(ci.high - 10 / 3.2469727802368552) < 1e-12);
}

TEST_CASE("stability: chi-squared intervals with SP 1065 EDF cover the true AVAR") {
  // 400 white-FM records of 1024 points; the true AVAR at m is the white-FM level / m.
  // A 90% interval should contain it about 90% of the time.
  for (const std::uint64_t m : {4u, 32u}) {
    int inside = 0;
    const int runs = 400;
    for (int r = 0; r < runs; ++r) {
      const auto x = series(0, 1024, 1000 + static_cast<std::uint64_t>(r));
      const double truth = 1e12 / static_cast<double>(m); // sigma^2 (1e6)^2 per unit tau
      const double est = avar_d(x, m);
      const auto ci = chi2_interval(est, edf_avar(1024, m, 0), 0.1);
      inside += ci.low <= truth && truth <= ci.high;
    }
    CHECK(inside > runs * 84 / 100);
    CHECK(inside < runs * 96 / 100);
  }
}

TEST_CASE("stability: the three-cornered hat separates three clocks") {
  // Three white-FM clocks with variances 1, 4 and 9 (relative); pairwise differences.
  const std::size_t n = 1 << 15;
  const auto a = series(0, n, 7), b = series(0, n, 8), c = series(0, n, 9);
  std::vector<std::int64_t> ab(n), ac(n), bc(n);
  for (std::size_t i = 0; i < n; ++i) {
    ab[i] = a[i] - 2 * b[i];
    ac[i] = a[i] - 3 * c[i];
    bc[i] = 2 * b[i] - 3 * c[i];
  }
  const auto h = three_cornered_hat(avar_d(ab, 8), avar_d(ac, 8), avar_d(bc, 8));
  const double unit = avar_d(a, 8);
  CHECK(std::fabs(h.a / unit - 1) < 0.15);
  CHECK(std::fabs(h.b / unit - 4) < 0.4);
  CHECK(std::fabs(h.c / unit - 9) < 0.9);
  // Exact algebra: the pairwise sums are reproduced.
  CHECK(three_cornered_hat(5, 10, 13).a == 1.0);
  CHECK(three_cornered_hat(5, 10, 13).b == 4.0);
  CHECK(three_cornered_hat(5, 10, 13).c == 9.0);
}
