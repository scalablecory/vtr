#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#include <vtr/robust/change.hpp>
#include <vtr/robust/consistency.hpp>
#include <vtr/robust/moments.hpp>
#include <vtr/robust/quantile.hpp>
#include <vtr/robust/rolling.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::robust;
using vtr::wide::Int;
using vtr::wide::UInt;

namespace {
struct rng {
  std::uint64_t s;
  std::uint64_t next() noexcept {
    std::uint64_t z = (s += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
  double uniform() noexcept { return static_cast<double>(next() >> 11) * 0x1p-53; }
  // Standard normal by Marsaglia's polar method.
  double normal() noexcept {
    for (;;) {
      const double u = 2 * uniform() - 1, v = 2 * uniform() - 1;
      const double q = u * u + v * v;
      if (q > 0 && q < 1)
        return u * std::sqrt(-2 * std::log(q) / q);
    }
  }
};
} // namespace

TEST_CASE("robust: exact variance equals the pairwise-difference identity") {
  rng r{1};
  for (int t = 0; t < 200; ++t) {
    exact_moments m;
    std::vector<std::int64_t> x;
    const int n = 2 + static_cast<int>(r.next() % 60);
    for (int i = 0; i < n; ++i) {
      x.push_back(static_cast<std::int64_t>(r.next()) >> (r.next() % 64));
      m.add(x.back());
    }
    // var = sum_{i<j} (x_i - x_j)^2 / (n (n - 1)), all exact.
    UInt<256> pairs;
    for (int i = 0; i < n; ++i)
      for (int j = i + 1; j < n; ++j)
        pairs += UInt<256>(vtr::wide::square(Int<128>(x[i]) - Int<128>(x[j])));
    const auto v = m.variance();
    REQUIRE(vtr::wide::mul_full(v.num, Int<256>(UInt<256>(std::uint64_t(n) * (n - 1)))) ==
            vtr::wide::mul_full(Int<256>(pairs), Int<256>(v.den)));
  }
}

TEST_CASE("robust: exact moments merge to the same sums as one pass") {
  rng r{2};
  exact_moments all, a, b;
  exact_covariance call, ca, cb;
  for (int i = 0; i < 1000; ++i) {
    const auto x = static_cast<std::int64_t>(r.next());
    const auto y = static_cast<std::int64_t>(r.next()) >> 3;
    all.add(x);
    call.add(x, y);
    (i % 3 ? a : b).add(x);
    (i % 3 ? ca : cb).add(x, y);
  }
  a.merge(b);
  ca.merge(cb);
  CHECK(a.sum() == all.sum());
  CHECK(a.sum_of_squares() == all.sum_of_squares());
  CHECK_EQ(a.count(), 1000u);
  CHECK(ca.covariance().num == call.covariance().num);
}

TEST_CASE("robust: exact covariance gives the regression slope and correlation") {
  exact_covariance c;
  for (std::int64_t i = 0; i < 100; ++i)
    c.add(i, 3 * i + 7); // exact line
  const auto s = c.slope();
  CHECK(s.num == Int<256>(3) * Int<256>(s.den));
  CHECK(std::fabs(c.correlation() - 1.0) < 1e-15);
  exact_covariance flat;
  flat.add(1, 2);
  flat.add(1, 5);
  CHECK(flat.correlation() == 0.0);
}

TEST_CASE("robust: weighted moments match the two-pass formulas and merge") {
  rng r{3};
  weighted_moments all, a, b;
  std::vector<double> xs, ws;
  for (int i = 0; i < 5000; ++i) {
    const double x = 1e6 + r.normal(); // a large offset: the naive formula would cancel
    const double w = 0.5 + r.uniform();
    xs.push_back(x);
    ws.push_back(w);
    all.add(x, w);
    (i % 2 ? a : b).add(x, w);
  }
  // The reference works on x - 1e6 (exact for these values), so its own rounding is
  // far below the incremental algorithm's.
  double wsum = 0, w2 = 0, mean = 0;
  for (std::size_t i = 0; i < xs.size(); ++i) {
    wsum += ws[i];
    w2 += ws[i] * ws[i];
    mean += ws[i] * (xs[i] - 1e6);
  }
  mean = mean / wsum + 1e6;
  double m2 = 0;
  for (std::size_t i = 0; i < xs.size(); ++i)
    m2 += ws[i] * (xs[i] - mean) * (xs[i] - mean);
  const double var = m2 / (wsum - w2 / wsum);
  // Each incremental step rounds at the mean's ulp (1.2e-10 at 1e6): about 1e-14
  // relative after 5000 samples.
  CHECK(std::fabs(all.mean() - mean) < 1e-14 * mean);
  CHECK(std::fabs(all.variance() - var) < 1e-9 * var);
  a.merge(b);
  CHECK(std::fabs(a.mean() - mean) < 1e-14 * mean);
  CHECK(std::fabs(a.variance() - var) < 1e-9 * var);
  CHECK(std::fabs(all.mean_variance() - 1.0 / wsum) < 1e-18);
}

TEST_CASE("robust: exponentially weighted moments track a level") {
  ew_moments e(0.1);
  for (int i = 0; i < 10; ++i)
    e.add(5.0);
  CHECK(e.mean() == 5.0);
  CHECK(e.variance() == 0.0);
  for (int i = 0; i < 200; ++i)
    e.add(9.0); // a step: the mean converges as (0.9)^n
  CHECK(std::fabs(e.mean() - 9.0) < 1e-8);
  rng r{4};
  ew_moments n(0.01);
  for (int i = 0; i < 20000; ++i)
    n.add(r.normal() * 2.0);
  CHECK(std::fabs(n.variance() - 4.0) < 1.2); // a 1%-weighted estimate of 4
}

TEST_CASE("robust: rolling median and MAD equal brute force, duplicates included") {
  rng r{5};
  for (std::size_t w = 1; w <= 33; ++w) {
    std::vector<std::int64_t> ring(w), sorted(w);
    std::vector<std::uint64_t> scratch(w);
    rolling_window win(ring, sorted, scratch);
    std::vector<std::int64_t> hist;
    for (int i = 0; i < 600; ++i) {
      // Small range: many ties.
      const std::int64_t x = static_cast<std::int64_t>(r.next() % 9) - 4 +
                             (i % 50 == 0 ? 1000 : 0) * ((i / 50) % 2 ? 1 : -1);
      win.push(x);
      hist.push_back(x);
      std::vector<std::int64_t> last(hist.end() - static_cast<std::ptrdiff_t>(win.size()),
                                     hist.end());
      std::sort(last.begin(), last.end());
      const std::size_t n = last.size();
      const std::int64_t m2 = n % 2 ? 2 * last[n / 2] : last[n / 2 - 1] + last[n / 2];
      REQUIRE(win.median_x2() == m2);
      REQUIRE(win.min() == last.front());
      REQUIRE(win.max() == last.back());
      std::vector<std::uint64_t> dev;
      for (const auto v : last)
        dev.push_back(static_cast<std::uint64_t>(std::llabs(2 * v - m2)));
      std::sort(dev.begin(), dev.end());
      const std::uint64_t mad4 = n % 2 ? 2 * dev[n / 2] : dev[n / 2 - 1] + dev[n / 2];
      REQUIRE(win.mad_x4() == mad4);
    }
  }
}

TEST_CASE("robust: Hampel flags spikes and rarely flags clean Gaussian noise") {
  rng r{6};
  std::vector<std::int64_t> ring(31), sorted(31);
  std::vector<std::uint64_t> scratch(31);
  rolling_window win(ring, sorted, scratch);
  const hampel h; // 3 sigma
  int false_alarms = 0, missed = 0, spikes = 0;
  for (int i = 0; i < 100000; ++i) {
    std::int64_t x = static_cast<std::int64_t>(std::llround(r.normal() * 1000.0));
    const bool spike = i % 97 == 0 && i > 100;
    if (spike) {
      x += (i % 2 ? 1 : -1) * 20000; // 20 sigma
      ++spikes;
    }
    const bool flagged = win.full() && h.outlier(win, x);
    if (spike && !flagged)
      ++missed;
    if (!spike && flagged)
      ++false_alarms;
    if (!spike)
      win.push(x); // spikes are kept out of the window
  }
  CHECK_EQ(spikes, 1029); // multiples of 97 in (100, 100000)
  CHECK_EQ(missed, 0);
  // P(|z| > 3) = 0.27% with a known scale; a 31-sample MAD varies by about 25%, which
  // roughly triples the rate. A wrong scale (a missing 1.4826, a MAD of the wrong
  // samples) gives several percent or none.
  CHECK(false_alarms < 100000 * 15 / 1000);
  CHECK(false_alarms > 100000 * 2 / 1000);
  // A constant window: min_mad keeps a change of one resolution step from being flagged.
  std::vector<std::int64_t> r2(8), s2(8);
  std::vector<std::uint64_t> sc2(8);
  rolling_window flat(r2, s2, sc2);
  for (int i = 0; i < 8; ++i)
    flat.push(100);
  CHECK(!hampel(44478, 10000, 4).outlier(flat, 101));
  CHECK(hampel(44478, 10000, 4).outlier(flat, 110));
}

// Review NM-2: the candidate is not bounded like the window's samples; 2 x - 2 median
// used to overflow int64 (UB; wrapping, INT64_MIN + 1002 against 1000..1004 gave 0).
TEST_CASE("robust: Hampel flags candidates at the limits of int64") {
  std::vector<std::int64_t> r(8), s(8);
  std::vector<std::uint64_t> sc(8);
  rolling_window w(r, s, sc);
  for (std::int64_t v = 1000; v <= 1004; ++v)
    w.push(v);
  const hampel h;
  constexpr auto lo = std::numeric_limits<std::int64_t>::min();
  constexpr auto hi = std::numeric_limits<std::int64_t>::max();
  CHECK(h.outlier(w, lo + 1002));
  CHECK(h.outlier(w, lo));
  CHECK(h.outlier(w, hi));
  CHECK(h.outlier(w, hi - 1000));
  CHECK(!h.outlier(w, 1002));
}

TEST_CASE("robust: P-squared quantiles approach the exact ones") {
  rng r{7};
  p2_quantile med(0.5), q95(0.95), q01(0.01);
  std::vector<double> xs;
  for (int i = 0; i < 100000; ++i) {
    const double x = r.normal();
    xs.push_back(x);
    med.add(x);
    q95.add(x);
    q01.add(x);
  }
  std::sort(xs.begin(), xs.end());
  CHECK(std::fabs(med.value() - xs[50000]) < 0.01);
  CHECK(std::fabs(q95.value() - xs[95000]) < 0.02);
  CHECK(std::fabs(q01.value() - xs[1000]) < 0.05);
  p2_quantile few(0.5);
  few.add(3);
  few.add(1);
  few.add(2);
  CHECK(few.value() == 2.0);
}

TEST_CASE("robust: CUSUM rarely alarms on noise and finds a one-sigma step quickly") {
  rng r{8};
  // In control: k = 0.5, h = 5 has a one-sided average run length of about 930 samples.
  cusum c(0.5, 5.0);
  int alarms = 0;
  for (std::uint64_t i = 0; i < 200000; ++i)
    if (c.add(r.normal(), i).direction != 0)
      ++alarms;
  CHECK(alarms > 200000 / 1500);
  CHECK(alarms < 200000 / 300);
  // A +1 sigma shift at sample 5000: detected within tens of samples (ARL ~ 10).
  int total_delay = 0, trials = 0;
  for (int t = 0; t < 200; ++t) {
    cusum d(0.5, 5.0);
    for (std::uint64_t i = 0; i < 6000; ++i) {
      const double z = r.normal() + (i >= 5000 ? 1.0 : 0.0);
      const auto a = d.add(z, i);
      if (a.direction != 0 && i >= 5000) {
        REQUIRE(a.direction == 1);
        total_delay += static_cast<int>(i - 5000);
        ++trials;
        CHECK(a.shift > 0.5);
        CHECK(a.onset + 60 > 5000);
        break;
      }
      if (a.direction != 0)
        d.reset(i + 1); // a false alarm before the step: carry on
    }
  }
  REQUIRE(trials == 200);
  CHECK(total_delay / trials < 16);
}

TEST_CASE("robust: NIS gates and its window mean detect a wrong noise model") {
  rng r{9};
  const double gate = nis_gate(1, 0.05); // 3.8415
  CHECK(std::fabs(gate - 3.841458820694124) < 1e-12);
  int over = 0;
  nis_monitor<100> right(1, 0.01), over_confident(1, 0.01), pessimistic(1, 0.01);
  for (int i = 0; i < 20000; ++i) {
    const double nu = r.normal() * 2.0; // true variance 4
    const double v = nis(nu, 4.0);
    over += v > gate;
    right.add(v);
    over_confident.add(nis(nu, 2.0));
    pessimistic.add(nis(nu, 8.0));
  }
  CHECK(std::fabs(over / 20000.0 - 0.05) < 0.007);
  CHECK(right.state() == consistency::consistent);
  CHECK(over_confident.state() == consistency::too_large);
  CHECK(pessimistic.state() == consistency::too_small);
  // Three correlated components: nu = L z with S = L L^T.
  vtr::linalg::matrix<3, 3> l{{1, 0, 0, 0.5, 2, 0, -0.3, 0.1, 0.7}};
  const auto s = l * vtr::linalg::transpose(l);
  nis_monitor<200> three(3, 0.01);
  for (int i = 0; i < 5000; ++i) {
    vtr::linalg::vector<3> z{{r.normal(), r.normal(), r.normal()}};
    three.add(nis(l * z, s));
  }
  CHECK(three.state() == consistency::consistent);
  CHECK(nis(vtr::linalg::vector<2>{{1, 1}}, vtr::linalg::matrix<2, 2>{{1, 2, 2, 1}}) ==
        vtr::fmath::inf);
}
