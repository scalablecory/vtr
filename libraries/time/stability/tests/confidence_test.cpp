// Noise identification, EDF and confidence intervals, and the three-cornered hat, on
// simulated power-law noise (white PM, white FM, random-walk FM from sums of normal
// deviates; flicker FM from the clock simulator).
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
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
// The modified Allan variance by its definition, in doubles (the reference for the EDF
// test; the library's exact one is streaming and tested elsewhere).
double mvar_d(const std::vector<std::int64_t>& x, std::size_t m) {
  const std::size_t n = x.size();
  double sum = 0;
  std::size_t count = 0;
  for (std::size_t j = 0; j + 3 * m <= n; ++j) {
    double s = 0;
    for (std::size_t i = j; i < j + m; ++i)
      s += static_cast<double>(x[i + 2 * m] - 2 * x[i + m] + x[i]);
    sum += s * s;
    ++count;
  }
  const double mm = static_cast<double>(m);
  return sum / (2 * mm * mm * mm * mm * static_cast<double>(count));
}
std::vector<std::int64_t> noise(int alpha, std::size_t n, std::uint64_t seed) {
  return alpha == -1 ? flicker_fm(n, seed) : series(alpha, n, seed);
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
  // The fewest points m = 1 takes: finite for every noise type, and none for RW FM, whose
  // formula has a pole there.
  for (const int alpha : {2, 1, 0, -1})
    CHECK(edf_avar(3, 1, alpha) > 0.0 && std::isfinite(edf_avar(3, 1, alpha)));
  CHECK(edf_avar(3, 1, -2) == 0.0);
  CHECK(std::fabs(edf_avar(4, 1, -2) - 8.0) < 1e-12);
  const auto ci = chi2_interval(1.0, 10.0, 0.05);
  CHECK(std::fabs(ci.low - 10 / 20.483177350807395) < 1e-12);
  CHECK(std::fabs(ci.high - 10 / 3.2469727802368552) < 1e-12);
}

TEST_CASE("stability: Greenhall EDF matches the spread of simulated estimates") {
  // The reference is the definition of EDF: an estimate s2 with nu degrees of freedom has
  // Var(s2) = 2 E[s2]^2 / nu, so nu = 2 mean^2 / variance over many independent records.
  // 400 records give that ratio to about 7% (one sigma); the bound is 20%.
  constexpr std::size_t n = 256;
  constexpr int runs = 400;
  struct row {
    variance_kind k;
    int alpha;
    std::size_t m;
  };
  const row rows[] = {
      {variance_kind::avar, 2, 1},   {variance_kind::avar, 2, 8},   {variance_kind::avar, 0, 1},
      {variance_kind::avar, 0, 16},  {variance_kind::avar, -1, 4},  {variance_kind::avar, -2, 4},
      {variance_kind::avar, -2, 32}, {variance_kind::mvar, 2, 4},   {variance_kind::mvar, 0, 8},
      {variance_kind::mvar, -1, 4},  {variance_kind::mvar, -2, 16}, {variance_kind::hvar, 2, 4},
      {variance_kind::hvar, 0, 8},   {variance_kind::hvar, -2, 8},  {variance_kind::hvar, -1, 16},
  };
  for (const row& w : rows) {
    double sum = 0, sum2 = 0;
    for (int r = 0; r < runs; ++r) {
      const auto x =
          noise(w.alpha, n,
                5000 + static_cast<std::uint64_t>(r) * 7 + static_cast<std::uint64_t>(w.alpha + 3));
      const double v = w.k == variance_kind::avar   ? avar_d(x, w.m)
                       : w.k == variance_kind::mvar ? mvar_d(x, w.m)
                                                    : hvar(x, w.m, 1)->to_double();
      sum += v;
      sum2 += v * v;
    }
    const double mean = sum / runs, var = sum2 / runs - mean * mean;
    const double simulated = 2 * mean * mean / var;
    const double edf = edf_greenhall(w.k, n, w.m, w.alpha);
    const double ratio = edf / simulated;
    if (!(ratio > 0.8 && ratio < 1.25))
      std::fprintf(stderr, "  kind %d alpha %d m %zu: edf %.2f, simulated %.2f\n",
                   static_cast<int>(w.k), w.alpha, w.m, edf, simulated);
    CHECK(ratio > 0.8);
    CHECK(ratio < 1.25);
  }
}

TEST_CASE("stability: Greenhall EDF agrees with SP 1065's AVAR formulas and refuses what it "
          "cannot cover") {
  // The empirical formulas approximate the exact algorithm: within 10% where both apply.
  for (const int alpha : {2, 0, -1, -2})
    for (const std::size_t m : {1u, 4u, 16u, 64u}) {
      const double g = edf_greenhall(variance_kind::avar, 1024, m, alpha);
      const double e = edf_avar(1024, m, alpha);
      CHECK(g > 0);
      // Random-walk FM at m = 1 is where the models part: in continuous time adjacent
      // second differences of phase correlate by 1/4 (exact EDF (N - 2) / 1.125, below);
      // SP 1065's fit follows the discrete double sum, whose differences are independent.
      if (alpha == -2 && m == 1)
        continue;
      if (std::fabs(g / e - 1) >= 0.1)
        std::fprintf(stderr, "  avar alpha %d m %zu: greenhall %.2f, sp1065 %.2f\n", alpha, m, g,
                     e);
      CHECK(std::fabs(g / e - 1) < 0.1);
    }
  // Flicker PM (review M3T-5): the F = m model (phase averaged over one sample, the
  // paper's convention) is within 10% of SP 1065's fit for small m and parts from it as m
  // grows, since point samples of flicker PM depend on the measurement bandwidth: 20.7
  // against 22.3 at m = 16 (N = 8m + 1), 80 against 99 at 1000, 273 against 568 at 1e6.
  for (const std::size_t m : {1u, 4u, 16u}) {
    const double g = edf_greenhall(variance_kind::avar, 8 * m + 1, m, 1);
    const double e = edf_avar(8 * m + 1, m, 1);
    std::printf("flicker PM m %zu: greenhall %.2f, sp1065 %.2f\n", m, g, e);
    CHECK(std::fabs(g / e - 1) < 0.1);
  }
  {
    const double g = edf_greenhall(variance_kind::avar, 8001, 1000, 1);
    CHECK(g / edf_avar(8001, 1000, 1) < 0.9); // the documented divergence
    CHECK(g > 70);
  }
  CHECK(edf_greenhall(variance_kind::avar, 10, 5, 0) == 0.0);     // N < 2m + 1
  CHECK(edf_greenhall(variance_kind::mvar, 11, 4, 0) == 0.0);     // N < 3m
  CHECK(edf_greenhall(variance_kind::hvar, 12, 4, 0) == 0.0);     // N < 3m + 1
  CHECK(edf_greenhall(variance_kind::avar, 1000, 10, 3) == 0.0);  // no such noise
  CHECK(edf_greenhall(variance_kind::avar, 1000, 10, -3) == 0.0); // AVAR diverges
  CHECK(edf_greenhall(variance_kind::hvar, 1000, 10, -4) > 0);    // HVAR does not
  CHECK(edf_greenhall(variance_kind::avar, 1000, 0, 0) == 0.0);
  // White FM at m = 1: the second differences are an MA(1) with correlation -1/2, so the
  // exact EDF of their mean square over N - 2 terms is 2 (N - 2) / 3; MVAR equals AVAR there.
  CHECK(std::fabs(edf_greenhall(variance_kind::avar, 1024, 1, 0) / (2.0 * 1022 / 3) - 1) < 0.005);
  CHECK(std::fabs(edf_greenhall(variance_kind::avar, 1024, 1, -2) / (1022 / 1.125) - 1) < 0.005);
  CHECK(std::fabs(edf_greenhall(variance_kind::mvar, 1024, 1, 0) /
                      edf_greenhall(variance_kind::avar, 1024, 1, 0) -
                  1) < 1e-9);
  CHECK(std::fabs(edf_greenhall(variance_kind::mvar, 1024, 1, -2) /
                      edf_greenhall(variance_kind::avar, 1024, 1, -2) -
                  1) < 1e-9);
  // White PM, unmodified, records of at most d m terms (review NM-13: refused with 0).
  // Exact EDF (tr S)^2 / tr(S^2) from the terms' covariance: point-sample differences with
  // binomial coefficients, so lag k m has covariance c_k (AVAR 6, -4, 1; HVAR 20, -15, 6,
  // -1) and other lags none.
  const auto exact = [](double terms, double m, std::initializer_list<double> c) {
    double den = 0, k = 0, c0 = *c.begin();
    for (const double ck : c) {
      const double pairs = k == 0 ? terms : 2 * std::max(0.0, terms - k * m);
      den += pairs * ck * ck;
      ++k;
    }
    return terms * c0 * terms * c0 / den;
  };
  const double wpm_a = edf_greenhall(variance_kind::avar, 64, 16, 2);  // 32 terms
  const double wpm_h = edf_greenhall(variance_kind::hvar, 300, 64, 2); // 108 terms
  CHECK(std::fabs(wpm_a / exact(32, 16, {6, -4, 1}) - 1) < 1e-9);
  CHECK(std::fabs(wpm_h / exact(108, 64, {20, -15, 6, -1}) - 1) < 1e-9);
  CHECK(edf_greenhall(variance_kind::avar, ~std::size_t{0}, ~std::size_t{0} / 2, 0) == 0.0);
  // Long records and large m stay finite (the F -> infinity limit past m (d + 1) = 100).
  const double big = edf_greenhall(variance_kind::avar, 1 << 20, 4096, -2);
  CHECK(big > 1);
  CHECK(big < 1e6);
}

// Review M3T-13: past 4096 correlated lags the sum is a trapezoid rule on a coarser grid
// (cost bounded, not O(m)); it stays within 0.05% of the full sum, for every noise each
// variance converges at, long and short records, and m not a multiple of the step.
TEST_CASE("stability: Greenhall EDF's large-m sum matches the full sum") {
  using vtr::stability::detail::gr_inverse_edf;
  double worst = 0;
  for (const int d : {2, 3})
    for (const bool modified : {false, true})
      for (const int alpha : {2, 1, 0, -1, -2, -3, -4}) {
        if (alpha + 2 * d <= 1)
          continue;
        for (const double m : {1500.0, 4099.0, 20000.0})
          for (const double r : {1.5, 8.0}) { // N / L
            const double l = (modified ? m : 1) + d * m;
            const double terms = std::floor(r * l) - l + 1;
            const double j = std::min(terms, (d + 1) * m);
            const double f = modified ? 1.0 : alpha <= 0 ? 0.0 : m;
            const double fast = gr_inverse_edf(j, terms, m, f, alpha, d);
            const double full = gr_inverse_edf(j, terms, m, f, alpha, d, 0, 1e18);
            const double e = std::fabs(fast / full - 1);
            worst = std::max(worst, e);
            if (e >= 5e-4)
              std::printf("  d %d %s alpha %d m %g r %g: %.3g\n", d, modified ? "mod" : "unmod",
                          alpha, m, r, e);
            CHECK(e < 5e-4);
          }
      }
  std::printf("EDF large-m sum: worst relative difference %.3g\n", worst);
  // And the cost no longer grows with m: at m = 1e8 the full sum is 3e8 lags (minutes;
  // 9 s at 1e6 before), the blocks a few thousand.
  const auto t0 = std::chrono::steady_clock::now();
  CHECK(edf_greenhall(variance_kind::avar, 800'000'001, 100'000'000, 1) > 1);
  CHECK(edf_greenhall(variance_kind::hvar, 800'000'001, 100'000'000, -4) > 1);
  const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  std::printf("EDF at m = 1e8: %.3g s\n", secs);
  // Milliseconds natively; the bound only has to tell blocks from the full sum (minutes),
  // and holds under qemu-user (linux-aarch64, 1.1 s there on a loaded host) and ASan.
  CHECK(secs < 10.0);
}

TEST_CASE("stability: Total estimators' bias against simulation") {
  // The mean of each estimator over many records, against the mean of the variance it
  // extends (unbiased), compared with the SP 1065 factor.
  constexpr std::size_t n = 256;
  constexpr int runs = 300;
  struct row {
    int alpha;
    std::size_t m;
  };
  // Flicker FM at m = 96 resolves its coefficient (review NM-10: at m = 32 the factor is
  // 0.94 and a coefficient of 0.3 instead of 1 / (3 ln 2) moves it by only 0.022).
  // Measured: 1.017, 0.942, 0.790 and 0.813 against 1.000, 0.940, 0.820 and 0.812.
  for (const row w : {row{0, 32}, row{-1, 32}, row{-1, 96}, row{-2, 64}}) {
    double tot = 0, av = 0;
    for (int r = 0; r < runs; ++r) {
      const auto x = noise(w.alpha, n, 9000 + static_cast<std::uint64_t>(r));
      tot += totvar(x, w.m, 1)->to_double();
      av += avar_d(x, w.m);
    }
    const double measured = tot / av, predicted = totvar_bias(n, w.m, w.alpha);
    if (std::fabs(measured - predicted) >= 0.05)
      std::fprintf(stderr, "  totvar alpha %d m %zu: measured %.3f, SP 1065 %.3f\n", w.alpha, w.m,
                   measured, predicted);
    CHECK(std::fabs(measured - predicted) < 0.05);
  }
  CHECK(totvar_bias(256, 32, 2) == 0.0); // not defined for PM noise
  CHECK(totvar_bias(256, 0, 0) == 0.0);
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

TEST_CASE("stability: the N-cornered hat separates five clocks and skips unmarked ones") {
  // Five white-FM clocks with variances 1, 4, 9, 16 and 25 (relative): every pairwise
  // difference, and a sixth slot left unmarked (its pairs hold garbage that must be ignored).
  const std::size_t n = 1 << 15;
  std::vector<std::vector<std::int64_t>> c;
  for (std::uint64_t k = 0; k < 5; ++k) {
    auto s = series(0, n, 20 + k);
    for (auto& v : s)
      v *= static_cast<std::int64_t>(k + 1);
    c.push_back(s);
  }
  std::array<std::array<double, 6>, 6> pair{};
  std::vector<std::int64_t> d(n);
  for (std::size_t i = 0; i < 5; ++i)
    for (std::size_t j = i + 1; j < 5; ++j) {
      for (std::size_t k = 0; k < n; ++k)
        d[k] = c[i][k] - c[j][k];
      pair[i][j] = avar_d(d, 8);
    }
  for (std::size_t i = 0; i < 5; ++i)
    pair[i][5] = -1e30;
  const auto v = n_cornered_hat(pair, {true, true, true, true, true, false});
  const double unit = avar_d(series(0, n, 20), 8);
  for (std::size_t i = 0; i < 5; ++i) {
    const double want = static_cast<double>((i + 1) * (i + 1));
    std::printf("N-cornered hat: clock %zu %.3g (want %.3g)\n", i, v[i] / unit, want);
    CHECK(std::fabs(v[i] / unit / want - 1) < 0.15);
  }
  CHECK(v[5] == 0.0);
  // Exact algebra: with v = {1, 4, 9, 16} the pairwise sums give back v; three marked
  // clocks reduce to the three-cornered hat; fewer than three give nothing.
  std::array<std::array<double, 4>, 4> p4{};
  const double w[4] = {1, 4, 9, 16};
  for (std::size_t i = 0; i < 4; ++i)
    for (std::size_t j = i + 1; j < 4; ++j)
      p4[i][j] = w[i] + w[j];
  const auto e = n_cornered_hat(p4, {true, true, true, true});
  for (std::size_t i = 0; i < 4; ++i)
    CHECK(e[i] == w[i]);
  const auto t = n_cornered_hat(p4, {true, false, true, true});
  CHECK(t[0] == three_cornered_hat(p4[0][2], p4[0][3], p4[2][3]).a);
  CHECK(t[3] == three_cornered_hat(p4[0][2], p4[0][3], p4[2][3]).c);
  CHECK(t[1] == 0.0);
  CHECK(n_cornered_hat(p4, {true, false, false, true})[0] == 0.0);
}
