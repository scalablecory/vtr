// EDF of the Total and Theo estimators and the MTOT and HTOT bias factors, against the
// exact values of edf_reference.py (quadratic forms in the simulated noise, no Monte Carlo
// spread) and, to check that reference, against the spread and mean of the library's own
// estimators over simulated records.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include <vtr/stability/confidence.hpp>
#include <vtr/stability/theo.hpp>
#include <vtr/stability/total.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::stability;

namespace {

struct reference_row {
  const char* name;
  std::size_t n, m;
  int alpha;
  double edf;
  double bias; // E[estimator] / E[MVAR, HVAR or AVAR]; 0 where not tabulated
};
constexpr reference_row reference[] = {
#include "edf_reference.inc"
};

// Seeded normal deviates (splitmix64, Marsaglia polar).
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

// Power-law phase noise as edf_reference.py models it: white or Kasdin flicker noise
// (h_k = h_{k-1} (k - 1/2) / k), summed p times; alpha 2, 1, 0, -1, -2, -3, -4.
std::vector<std::int64_t> power_law(int alpha, std::size_t n, std::uint64_t seed) {
  normal_source g(seed);
  const bool flicker = (alpha % 2) != 0;
  const int sums = (2 - alpha + (flicker ? -1 : 0)) / 2;
  std::vector<double> w(n), v(n, 0.0);
  for (auto& x : w)
    x = g.normal();
  if (flicker) {
    std::vector<double> h(n);
    h[0] = 1;
    for (std::size_t k = 1; k < n; ++k)
      h[k] = h[k - 1] * (static_cast<double>(k) - 0.5) / static_cast<double>(k);
    for (std::size_t i = 0; i < n; ++i)
      for (std::size_t k = 0; k <= i; ++k)
        v[i] += h[k] * w[i - k];
  } else {
    v = w;
  }
  for (int s = 0; s < sums; ++s)
    for (std::size_t i = 1; i < n; ++i)
      v[i] += v[i - 1];
  std::vector<std::int64_t> x(n);
  for (std::size_t i = 0; i < n; ++i)
    x[i] = static_cast<std::int64_t>(std::llround(v[i] * 1e6));
  return x;
}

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

double estimator(const char* name, const std::vector<std::int64_t>& x, std::size_t m) {
  if (std::strcmp(name, "totvar") == 0)
    return totvar(x, m, 1)->to_double();
  if (std::strcmp(name, "mtotvar") == 0)
    return mtotvar(x, m, 1)->to_double();
  if (std::strcmp(name, "htotvar") == 0)
    return htotvar(x, m, 1)->to_double();
  return theo1(x, m, 1)->value.to_double();
}

double base(const char* name, const std::vector<std::int64_t>& x, std::size_t m) {
  if (std::strcmp(name, "totvar") == 0)
    return avar(x, m, 1)->to_double();
  if (std::strcmp(name, "mtotvar") == 0)
    return mvar_d(x, m);
  return hvar(x, m, 1)->to_double();
}

const reference_row* find(const char* name, std::size_t n, std::size_t m, int alpha) {
  for (const auto& r : reference)
    if (std::strcmp(r.name, name) == 0 && r.n == n && r.m == m && r.alpha == alpha)
      return &r;
  return nullptr;
}

double shipped(const reference_row& r) {
  if (std::strcmp(r.name, "totvar") == 0)
    return edf_totvar(r.n, r.m, r.alpha);
  if (std::strcmp(r.name, "mtotvar") == 0)
    return edf_mtotvar(r.n, r.m, r.alpha);
  if (std::strcmp(r.name, "htotvar") == 0)
    return edf_htotvar(r.n, r.m, r.alpha);
  return edf_theo1(r.n, r.m, r.alpha);
}

} // namespace

// The reference itself: over 300 simulated records per row, the library's estimators have
// the EDF (2 mean^2 / variance, about 8% one sigma) and the bias (ratio of means, 1 to 2%)
// the quadratic forms give. This is what ties edf_reference.py's functionals to total.hpp
// and theo.hpp.
TEST_CASE("total EDF: the exact reference matches the spread of the library's estimators") {
  struct cell {
    const char* name;
    std::size_t n, m;
    int alpha;
  };
  // A cell per estimator and kind of noise (the whole 16 cells at 500 runs, about 760 s
  // under ASan on a loaded machine, agreed within 10%; edf_reference.py checks the forms).
  const cell cells[] = {
      {"mtotvar", 64, 4, 2}, {"mtotvar", 64, 4, -2}, {"htotvar", 65, 4, 0}, {"htotvar", 65, 4, -3},
      {"totvar", 64, 4, 0},  {"totvar", 64, 16, -1}, {"theo1", 64, 10, 2},  {"theo1", 64, 40, -1},
  };
  constexpr int runs = 300;
  for (const cell& c : cells) {
    const reference_row* ref = find(c.name, c.n, c.m, c.alpha);
    REQUIRE(ref != nullptr);
    double sum = 0, sum2 = 0, bsum = 0;
    for (int r = 0; r < runs; ++r) {
      const auto x = power_law(c.alpha, c.n, 7000 + static_cast<std::uint64_t>(r) * 13);
      const double v = estimator(c.name, x, c.m);
      sum += v;
      sum2 += v * v;
      if (ref->bias != 0)
        bsum += base(c.name, x, c.m);
    }
    const double mean = sum / runs, var = sum2 / runs - mean * mean;
    const double simulated = 2 * mean * mean / var;
    const double e = simulated / ref->edf - 1;
    const double b = ref->bias != 0 ? sum / bsum / ref->bias - 1 : 0.0;
    std::printf("  %s N %zu m %zu alpha %d: edf %.2f simulated %.2f (%+.3f), bias %+.4f\n", c.name,
                c.n, c.m, c.alpha, ref->edf, simulated, e, b);
    CHECK(std::fabs(e) < 0.2);
    CHECK(std::fabs(b) < 0.04);
  }
}

// TheoBR is Theo1 times a ratio averaged over AVAR(9 + 3i) / Theo1(12 + 4i), whose last
// terms (AVAR at N / 2) have one or two degrees of freedom: on short records its spread
// is much wider than Theo1's, so edf_theo1 is not its EDF except for white PM. Measured
// (the README's numbers): simulated EDF of TheoBR against edf_theo1.
TEST_CASE("total EDF: TheoBR's spread is wider than Theo1's; edf_theo1 overstates its EDF") {
  struct cell {
    std::size_t n, m;
    int alpha;
  };
  constexpr int runs = 250; // the README's numbers are from 400 runs and two more cells
  for (const cell c : {cell{64, 40, 0}, cell{64, 62, -1}, cell{96, 64, 2}}) {
    double sum = 0, sum2 = 0;
    for (int r = 0; r < runs; ++r) {
      const auto x = power_law(c.alpha, c.n, 31000 + static_cast<std::uint64_t>(r) * 17);
      const double v = theobr(x, c.m, 1)->value.to_double();
      sum += v;
      sum2 += v * v;
    }
    const double mean = sum / runs, var = sum2 / runs - mean * mean;
    const double simulated = 2 * mean * mean / var, edf = edf_theo1(c.n, c.m, c.alpha);
    std::printf("  theobr N %zu m %zu alpha %d: edf_theo1 %.2f simulated %.2f (%+.3f)\n", c.n, c.m,
                c.alpha, edf, simulated, simulated / edf - 1);
    if (c.alpha == 2)
      CHECK(std::fabs(simulated / edf - 1) < 0.2); // 250 runs: about 9% one sigma
    else
      CHECK(simulated < 0.7 * edf);
  }
}

// The shipped EDF functions against every row of the reference, within the accuracy the
// README states per estimator.
TEST_CASE("total EDF: the shipped functions are within their stated accuracy of the exact EDF") {
  double worst[4] = {};
  for (const auto& r : reference) {
    const double got = shipped(r);
    const int which = std::strcmp(r.name, "totvar") == 0    ? 0
                      : std::strcmp(r.name, "mtotvar") == 0 ? 1
                      : std::strcmp(r.name, "htotvar") == 0 ? 2
                                                            : 3;
    double bound = 0;
    if (which == 0)
      bound = 0.015;
    else if (which == 1 || which == 2)
      bound = (which == 1 ? r.alpha : r.alpha + 2) == 2 ? 0.05 : 0.03;
    else
      bound = r.m < 8 ? 0.06 : 0.045;
    if (which == 2 && r.m == 1)
      bound = 0.01; // HTOT at m = 1 is HVAR, with its own form
    if (which == 3 && r.alpha >= 1 && r.m > 512) {
      CHECK(got == 0.0); // PM noise past the table: not covered
      continue;
    }
    const double e = got / r.edf - 1;
    if (std::fabs(e) > std::fabs(worst[which]))
      worst[which] = e;
    if (!(std::fabs(e) < bound))
      std::printf("  %s N %zu m %zu alpha %d: exact %.3f, shipped %.3f (%+.3f)\n", r.name, r.n, r.m,
                  r.alpha, r.edf, got, e);
    CHECK(std::fabs(e) < bound);
  }
  std::printf("worst: TOT %+.4f MTOT %+.4f HTOT %+.4f Theo1 %+.4f\n", worst[0], worst[1], worst[2],
              worst[3]);
}

TEST_CASE("total EDF: HTOT's EDF is MTOT's on the frequency record; MTOT's equals TTOT's") {
  for (const std::size_t m : {2u, 5u, 16u, 100u})
    for (const int alpha : {0, -1, -2, -3, -4})
      CHECK(edf_htotvar(10 * m + 1, m, alpha) == edf_mtotvar(10 * m, m, alpha + 2));
  // At m = 1, HVAR of random-run FM: N - 3 independent third differences.
  CHECK(std::fabs(edf_htotvar(101, 1, -4) - 98) < 1e-9);
  // and MTOT (TOT) of random-walk FM: N - 2 independent second differences.
  CHECK(std::fabs(edf_mtotvar(100, 1, -2) - 98) < 1e-9);
  CHECK(std::fabs(edf_totvar(100, 1, -2) - 98) < 1e-9);
}

TEST_CASE("total EDF: refusals") {
  CHECK(edf_totvar(100, 0, 0) == 0.0);
  CHECK(edf_totvar(100, 10, 2) == 0.0); // TOTVAR is not for PM noise
  CHECK(edf_totvar(100, 10, 1) == 0.0);
  CHECK(edf_totvar(100, 10, -3) == 0.0); // nor does AVAR converge there
  CHECK(edf_totvar(100, 51, 0) == 0.0);  // past half the record
  CHECK(edf_totvar(2, 1, 0) == 0.0);
  CHECK(edf_mtotvar(100, 0, 0) == 0.0);
  CHECK(edf_mtotvar(29, 10, 0) == 0.0); // N < 3m
  CHECK(edf_mtotvar(30, 10, 0) > 0);
  CHECK(edf_mtotvar(100, 10, 3) == 0.0);
  CHECK(edf_mtotvar(100, 10, -3) == 0.0);
  CHECK(edf_htotvar(30, 10, 0) == 0.0); // N - 1 < 3m
  CHECK(edf_htotvar(31, 10, 0) > 0);
  CHECK(edf_htotvar(100, 10, 1) == 0.0);
  CHECK(edf_htotvar(100, 10, -5) == 0.0);
  CHECK(edf_theo1(100, 9, 0) == 0.0); // odd m
  CHECK(edf_theo1(100, 0, 0) == 0.0);
  CHECK(edf_theo1(100, 100, 0) == 0.0); // m <= N - 1
  CHECK(edf_theo1(101, 100, 0) > 0);
  CHECK(edf_theo1(100, 10, -3) == 0.0);
  const std::size_t huge = ~std::size_t{0};
  CHECK(edf_mtotvar(huge, huge / 2, 0) == 0.0); // 3m wraps: refused, not misread
  CHECK(edf_htotvar(huge, huge / 2, 0) == 0.0);
  // Long records stay finite and grow with N.
  CHECK(edf_mtotvar(std::size_t{1} << 40, 1000, -2) > edf_mtotvar(std::size_t{1} << 30, 1000, -2));
  CHECK(edf_theo1(std::size_t{1} << 40, 1000, 0) > edf_theo1(std::size_t{1} << 30, 1000, 0));
  CHECK(std::isfinite(edf_totvar(huge, 3, -1)));
}

// The bias factors against the exact ratio of expectations (independent of N: each MTOT
// segment has the same expectation), including every row of the reference.
TEST_CASE("total EDF: MTOT and HTOT bias factors match the exact ratio of expectations") {
  double worst = 0;
  for (const auto& r : reference) {
    if (r.bias == 0)
      continue;
    double got = 0;
    if (std::strcmp(r.name, "mtotvar") == 0)
      got = mtotvar_bias(r.m, r.alpha);
    else if (std::strcmp(r.name, "htotvar") == 0)
      got = htotvar_bias(r.m, r.alpha);
    else
      continue;
    // Flicker FM's factor moves with N by up to 5e-4 (Kasdin's discrete flicker noise starts
    // at the record's start, so it is not quite stationary); the table holds N = 3m + 8.
    const bool flicker_fm = (std::strcmp(r.name, "mtotvar") == 0 ? r.alpha : r.alpha + 2) == -1;
    const double bound = flicker_fm ? 6e-4 : 2e-4;
    const double e = got - r.bias;
    worst = std::fabs(e) > std::fabs(worst) ? e : worst;
    if (!(std::fabs(e) < bound))
      std::printf("  %s m %zu alpha %d: exact %.6f shipped %.6f\n", r.name, r.m, r.alpha, r.bias,
                  got);
    CHECK(std::fabs(e) < bound);
  }
  std::printf("bias: worst %+.2e\n", worst);
  // The tail past m = 16 by parity, against exact values (edf_reference.py, N = 4m) at odd
  // and even m to 256; the fit claims 3e-5. {m, alpha 2 .. -2}
  struct tail_row {
    std::size_t m;
    double b[5];
  };
  for (const tail_row& t : {tail_row{17, {0.992313, 0.852542, 0.771153, 0.717897, 0.678859}},
                            tail_row{33, {0.994129, 0.851520, 0.770694, 0.717672, 0.678775}},
                            tail_row{63, {0.994773, 0.851168, 0.770571, 0.717611, 0.678753}},
                            tail_row{127, {0.995050, 0.851047, 0.770536, 0.717591, 0.678747}},
                            tail_row{255, {0.995166, 0.851012, 0.770528, 0.717586, 0.678745}},
                            tail_row{256, {0.995268, 0.851015, 0.770528, 0.717586, 0.678745}}})
    for (int a = 0; a < 5; ++a)
      CHECK(std::fabs(mtotvar_bias(t.m, 2 - a) - t.b[a]) < 3e-5);
  // HTOT is MTOT on the frequency record; at m = 1 it is HVAR.
  for (const std::size_t m : {2u, 3u, 17u, 1000u})
    for (const int alpha : {0, -1, -2, -3, -4})
      CHECK(htotvar_bias(m, alpha) == mtotvar_bias(m, alpha + 2));
  CHECK(htotvar_bias(1, -2) == 1.0);
  CHECK(mtotvar_bias(1, 0) == 0.5);
  CHECK(mtotvar_bias(0, 0) == 0.0);
  CHECK(mtotvar_bias(8, 3) == 0.0);
  CHECK(mtotvar_bias(8, -3) == 0.0);
  CHECK(htotvar_bias(8, 1) == 0.0);
  // Large m approaches the limits (white PM 0.99527, random-walk FM 0.67874).
  CHECK(std::fabs(mtotvar_bias(1000000, 2) - 0.995268) < 1e-5);
  CHECK(std::fabs(mtotvar_bias(1000001, -2) - 0.678745) < 1e-5);
}
