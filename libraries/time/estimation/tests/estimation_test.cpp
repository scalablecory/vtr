#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#include <vtr/estimation/clock_model.hpp>
#include <vtr/estimation/kalman.hpp>
#include <vtr/estimation/regression.hpp>
#include <vtr/robust/consistency.hpp>
#include <vtr/stability/total.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::estimation;
using namespace vtr::linalg;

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
  double normal() noexcept {
    for (;;) {
      const double u = 2 * uniform() - 1, v = 2 * uniform() - 1;
      const double q = u * u + v * v;
      if (q > 0 && q < 1)
        return u * std::sqrt(-2 * std::log(q) / q);
    }
  }
};

// A conventional Kalman filter with the Joseph-form update, as the reference.
template <std::size_t N>
struct reference_kf {
  vector<N> x;
  matrix<N, N> p;
  void predict(const matrix<N, N>& f, const matrix<N, N>& q) {
    x = f * x;
    p = f * p * transpose(f) + q;
  }
  void update(const vector<N>& h, double z, double r) {
    const vector<N> ph = p * h;
    const double s = dot(h, ph) + r;
    const vector<N> k = (1.0 / s) * ph;
    x = x + (z - dot(h, x)) * k;
    const matrix<N, N> ikh = matrix<N, N>::identity() - outer(k, h);
    p = ikh * p * transpose(ikh) + r * outer(k, k);
  }
};

// Draws a clock state increment with covariance Q (positive semidefinite: a model with
// q3 = 0 has a singular Q, which Cholesky would refuse): Q = U D U^T, sample U sqrt(D) z.
template <std::size_t N>
vector<N> correlated(rng& r, const matrix<N, N>& q) {
  const auto f = vtr::estimation::detail::ud_psd(q);
  vector<N> z;
  for (std::size_t i = 0; i < N; ++i)
    z[i] = std::sqrt(f.d[i]) * r.normal();
  return f.u * z;
}
} // namespace

TEST_CASE("estimation: the UD filter equals a Joseph-form Kalman filter") {
  rng r{1};
  for (int t = 0; t < 100; ++t) {
    matrix<3, 3> f = clock_transition(0.5 + r.uniform());
    f(0, 2) += 0.1 * r.normal();
    const clock_noise n{1e-2, 1e-3 * r.uniform(), 1e-4 * r.uniform(), t % 2 ? 0.0 : 1e-5};
    const matrix<3, 3> q = clock_process_noise(n, 1.0);
    const matrix<3, 3> p0 = matrix<3, 3>::diagonal({1.0, 0.1, 0.01});
    ud_kalman<3> ud;
    REQUIRE(ud.init(vector<3>{{1, 0, 0}}, p0));
    reference_kf<3> ref{vector<3>{{1, 0, 0}}, p0};
    for (int k = 0; k < 200; ++k) {
      ud.predict(f, q);
      ref.predict(f, q);
      vector<3> h{{1, 0, 0}};
      if (k % 7 == 3)
        h = vector<3>{{1, 0.5, 0}}; // occasionally another measurement
      const double z = r.normal();
      const auto inn = ud.update(h, z, n.r);
      const double s_ref = dot(h, ref.p * h) + n.r;
      REQUIRE(std::fabs(inn.variance - s_ref) <= 1e-9 * s_ref);
      ref.update(h, z, n.r);
      for (std::size_t i = 0; i < 3; ++i)
        REQUIRE(std::fabs(ud.state()[i] - ref.x[i]) <= 1e-9 * (std::fabs(ref.x[i]) + 1e-6));
      const auto p = ud.covariance();
      for (std::size_t i = 0; i < 3; ++i) {
        REQUIRE(std::fabs(p(i, i) - ref.p(i, i)) <= 1e-8 * ref.p(i, i));
        REQUIRE(std::fabs(ud.variance(i) - p(i, i)) <= 1e-12 * p(i, i));
      }
    }
  }
}

TEST_CASE("estimation: the UD filter stays positive definite at clock scales") {
  // Phase in seconds with a 2 ns measurement and 1e-12-class oscillator: P spans 30
  // decades. After 10^5 updates every D stays positive and P stays symmetric.
  const clock_noise n{4e-18, 1e-24, 1e-32, 1e-44};
  ud_kalman<3> ud;
  REQUIRE(ud.init(vector<3>{}, matrix<3, 3>::diagonal({1e-12, 1e-16, 1e-24})));
  const auto f = clock_transition(1.0);
  const auto q = clock_process_noise(n, 1.0);
  rng r{2};
  for (int k = 0; k < 100000; ++k) {
    ud.predict(f, q);
    ud.update(vector<3>{{1, 0, 0}}, 2e-9 * r.normal(), n.r);
  }
  for (const double d : ud.d())
    CHECK(d > 0.0);
  const auto p = ud.covariance();
  CHECK(p(0, 0) > 0 && p(0, 0) < 4e-18);
  CHECK(p(1, 1) > 0 && p(1, 1) < 1e-20);
}

TEST_CASE("estimation: on a simulated clock the filter is consistent (NIS)") {
  rng r{3};
  const clock_noise n{1e-18, 1e-22, 3e-28, 1e-40};
  const double tau = 1.0;
  const auto f = clock_transition(tau);
  const auto q = clock_process_noise(n, tau);
  vector<3> truth{{1e-6, 3e-9, 1e-14}};
  ud_kalman<3> ud;
  REQUIRE(ud.init(vector<3>{}, matrix<3, 3>::diagonal({1e-10, 1e-14, 1e-24})));
  vtr::robust::nis_monitor<500> mon(1, 0.01);
  int inside = 0, total = 0;
  for (int k = 0; k < 20000; ++k) {
    truth = f * truth + correlated(r, q);
    const double z = truth[0] + std::sqrt(n.r) * r.normal();
    ud.predict(f, q);
    const auto inn = ud.update(vector<3>{{1, 0, 0}}, z, n.r);
    if (k > 2000) {
      mon.add(vtr::robust::nis(inn.residual, inn.variance));
      // The phase estimate lies within 3 sigma of the truth about 99.7% of the time.
      ++total;
      inside += std::fabs(ud.state()[0] - truth[0]) < 3 * std::sqrt(ud.variance(0));
    }
  }
  CHECK(mon.state() == vtr::robust::consistency::consistent);
  CHECK(inside > total * 99 / 100);
}

TEST_CASE("estimation: noise coefficients are recovered from simulated Allan variances") {
  // r = (10 ps)^2, q1 = 1e-22 (white FM), q2 = 3e-28 (random-walk FM): white PM
  // dominates below 3 s, white FM to 1000 s, random walk above.
  const clock_noise truth{1e-22, 1e-22, 3e-28, 0.0};
  rng r{4};
  const std::size_t count = 1 << 17;
  std::vector<std::int64_t> phase_fs(count); // phase in femtoseconds
  vector<3> s{};
  const auto f = clock_transition(1.0);
  const auto q = clock_process_noise(truth, 1.0);
  for (std::size_t k = 0; k < count; ++k) {
    s = f * s + correlated(r, q);
    const double meas = s[0] + std::sqrt(truth.r) * r.normal();
    phase_fs[k] = static_cast<std::int64_t>(std::llround(meas * 1e15));
  }
  std::array<avar_point, 13> pts{};
  for (std::size_t i = 0; i < pts.size(); ++i) {
    const std::uint64_t mm = std::uint64_t{1} << i; // 1, 2, 4, ... 4096
    const auto v = vtr::stability::avar(phase_fs, mm, 1'000'000'000'000'000);
    REQUIRE(v.has_value());
    pts[i] = {static_cast<double>(mm), v->to_double(),
              static_cast<double>(count) / static_cast<double>(mm)};
  }
  const auto fit = fit_noise(pts);
  REQUIRE(fit.ok);
  CHECK(fit.noise.r > truth.r * 0.7);
  CHECK(fit.noise.r < truth.r * 1.3);
  CHECK(fit.noise.q1 > truth.q1 * 0.7);
  CHECK(fit.noise.q1 < truth.q1 * 1.3);
  CHECK(fit.noise.q2 > truth.q2 * 0.4);
  CHECK(fit.noise.q2 < truth.q2 * 2.5);
  // The model's AVAR through the fit reproduces the measured points within their noise.
  for (const auto& p : pts)
    CHECK(std::fabs(model_avar(fit.noise, fit.drift, p.tau) / p.avar - 1) < 0.5);
}

TEST_CASE("estimation: the noise fit skips points that are not positive") {
  // Exact model points with three spoiled by a cornered hat (negative, zero, NaN): the
  // fit over the rest recovers the levels; with fewer than five left it is not ok.
  const clock_noise truth{4e-18, 1e-24, 1e-30, 1e-40};
  std::array<avar_point, 9> pts{};
  for (std::size_t i = 0; i < pts.size(); ++i) {
    const double tau = std::pow(4.0, static_cast<double>(i));
    pts[i] = {tau, model_avar(truth, 0.0, tau), 0.0};
  }
  pts[0].avar = -1e-20;
  pts[4].avar = 0.0;
  pts[8].avar = std::nan("");
  const auto fit = fit_noise(pts);
  REQUIRE(fit.ok);
  CHECK(std::fabs(fit.noise.r / truth.r - 1) < 1e-6);
  CHECK(std::fabs(fit.noise.q1 / truth.q1 - 1) < 1e-6);
  CHECK(std::fabs(fit.noise.q2 / truth.q2 - 1) < 1e-6);
  pts[1].avar = pts[2].avar = -1.0;
  CHECK(!fit_noise(pts).ok);
}

TEST_CASE("estimation: a fit to a point that is not finite is not ok") {
  const clock_noise truth{1e-18, 1e-22, 3e-26, 0.0};
  std::array<avar_point, 6> pts{};
  double tau = 1.0;
  for (auto& p : pts) {
    p.tau = tau;
    p.avar = model_avar(truth, 0.0, tau);
    tau *= 10.0;
  }
  REQUIRE(fit_noise(pts).ok);
  for (const double bad : {std::numeric_limits<double>::infinity(), 1e300}) {
    auto one = pts;
    one[3].tau = bad;
    CHECK(!fit_noise(one).ok);
  }
  pts[3].avar = std::numeric_limits<double>::infinity();
  CHECK(!fit_noise(pts).ok);
}

TEST_CASE("estimation: the holdover prediction variance matches Monte Carlo") {
  // Lock for 2000 s, then predict 600 s ahead with no measurements; the predicted phase
  // error's spread over 400 runs matches sqrt(predicted_phase_variance).
  const clock_noise n{1e-18, 1e-22, 3e-26, 0.0};
  const auto f = clock_transition(1.0);
  const auto q = clock_process_noise(n, 1.0);
  rng r{5};
  double sum_sq = 0, predicted = 0;
  const int runs = 400;
  for (int run = 0; run < runs; ++run) {
    vector<3> truth{};
    ud_kalman<3> ud;
    ud.init(vector<3>{}, matrix<3, 3>::diagonal({1e-12, 1e-16, 1e-30}));
    for (int k = 0; k < 2000; ++k) {
      truth = f * truth + correlated(r, q);
      ud.predict(f, q);
      ud.update(vector<3>{{1, 0, 0}}, truth[0] + std::sqrt(n.r) * r.normal(), n.r);
    }
    const double t = 600.0;
    vector<3> ahead = truth;
    for (int k = 0; k < 600; ++k)
      ahead = f * ahead + correlated(r, q);
    const double pred = (clock_transition(t) * ud.state())[0];
    sum_sq += (ahead[0] - pred) * (ahead[0] - pred);
    predicted += predicted_phase_variance(ud.covariance(), n, t);
  }
  const double ratio = (sum_sq / runs) / (predicted / runs);
  CHECK(ratio > 0.8);
  CHECK(ratio < 1.25); // 400 runs: about +/- 7% standard error
}

TEST_CASE("estimation: exact line fits are exact and slide without drift") {
  std::vector<exact_line::sample> buf(64), buf2(64);
  exact_line fit(buf);
  // y = 7 + 3x / 5 exactly, at irregular x (y integer when x is a multiple of 5).
  for (std::int64_t k = 0; k < 64; ++k) {
    const std::int64_t x = 1'000'000'000'000 + 5 * (k * k % 97);
    fit.add(x, 7 + 3 * (x - 1'000'000'000'000) / 5);
  }
  const auto s = fit.slope();
  CHECK(vtr::wide::Int<384>(s.num) * vtr::wide::Int<384>(5) ==
        vtr::wide::Int<384>(3) * vtr::wide::Int<384>(s.den));
  CHECK(fit.residual_ss().num.is_zero());
  const auto p = fit.predict(1'000'000'000'000 + 500);
  CHECK(p.num == vtr::wide::Int<384>(307) * vtr::wide::Int<384>(p.den));
  // Sliding: after many pushes, the window's fit equals a fresh fit of the same window.
  rng r{6};
  std::vector<exact_line::sample> hist;
  exact_line slide(buf2);
  for (int k = 0; k < 5000; ++k) {
    const std::int64_t x = k * 1000 + static_cast<std::int64_t>(r.next() % 100);
    const std::int64_t y = static_cast<std::int64_t>(r.next() % 1'000'000) - 500'000;
    slide.add(x, y);
    hist.push_back({x, y});
  }
  std::vector<exact_line::sample> buf3(64);
  exact_line fresh(buf3);
  for (std::size_t i = hist.size() - 64; i < hist.size(); ++i)
    fresh.add(hist[i].x, hist[i].y);
  const auto a = slide.slope(), b = fresh.slope();
  CHECK(vtr::wide::mul_full(a.num, vtr::wide::Int<384>(b.den)) ==
        vtr::wide::mul_full(b.num, vtr::wide::Int<384>(a.den)));
  CHECK(std::fabs(slide.residual_ss().to_double() / fresh.residual_ss().to_double() - 1) < 1e-15);
}

TEST_CASE("estimation: weighted line fit matches QR least squares") {
  rng r{7};
  weighted_line w;
  matrix<50, 2> a;
  vector<50> b;
  for (std::size_t i = 0; i < 50; ++i) {
    const double x = 1e4 + static_cast<double>(i) * 3.7 + r.uniform();
    const double sd = 0.5 + r.uniform();
    const double y = 2.0 - 1e-3 * x + sd * r.normal();
    w.add(x, y, 1.0 / (sd * sd));
    a(i, 0) = 1.0 / sd;
    a(i, 1) = x / sd;
    b[i] = y / sd;
  }
  const auto q = lstsq(a, b);
  REQUIRE(q.full_rank);
  CHECK(std::fabs(w.slope() - q.x[1]) < 1e-12);
  CHECK(std::fabs(w.predict(0.0) - q.x[0]) < 1e-7);
  CHECK(std::fabs(w.residual_ss() - q.residual_norm2) < 1e-9 * q.residual_norm2);
}

TEST_CASE("estimation: RLS identifies parameters and tracks a change") {
  rng r{8};
  rls<3> est(vector<3>{}, 1e6, 0.99);
  vector<3> theta{{1.0, -2.0, 0.5}};
  for (int k = 0; k < 3000; ++k) {
    if (k == 1500)
      theta[1] = -1.0; // the system changes
    const vector<3> h{{r.normal(), r.normal(), 1.0}};
    est.update(h, dot(h, theta) + 0.01 * r.normal());
    if (k == 1499)
      CHECK(std::fabs(est.theta()[1] + 2.0) < 0.01);
  }
  for (std::size_t i = 0; i < 3; ++i)
    CHECK(std::fabs(est.theta()[i] - theta[i]) < 0.01);
  // Without excitation the covariance does not wind up past its cap.
  for (int k = 0; k < 10000; ++k)
    est.update(vector<3>{{0, 0, 0}}, 0.0);
  CHECK(est.covariance()(0, 0) <= 3e6 * 1.0000001);
}

// Collinear features (1, c, c^2) at a constant c: the data fix only the sum, and with a
// flat prior the forgetting lets the unexcited directions wind up until the constant
// spills onto the others (review NM-1). A prior variance per parameter keeps each within
// its prior while the fit still matches the data.
TEST_CASE("estimation: RLS with per-parameter priors keeps unexcited parameters near zero") {
  rng r{10};
  rls<3> flat(vector<3>{}, 1e6, 0.9999);
  rls<3> prior(vector<3>{}, vector<3>{{1e6, 1.0, 0.01}}, 0.9999);
  const vector<3> h{{1.0, 5.0, 25.0}};
  for (int k = 0; k < 50000; ++k) {
    const double z = 30.0 + 0.1 * r.normal();
    flat.update(h, z);
    prior.update(h, z);
  }
  std::printf("collinear: flat prior theta1 %.3g theta2 %.3g, per-parameter prior theta1 "
              "%.3g theta2 %.3g\n",
              flat.theta()[1], flat.theta()[2], prior.theta()[1], prior.theta()[2]);
  CHECK(std::fabs(dot(h, prior.theta()) - 30.0) < 0.05);
  CHECK(prior.covariance()(1, 1) <= 1.0 * 1.0000001);
  CHECK(prior.covariance()(2, 2) <= 0.01 * 1.0000001);
  // Measured: the flat prior put 29 of the 30 on theta2 (1.15); with the priors theta1
  // is 0.0045 and theta2 0.010, a tenth of their prior standard deviations or less.
  CHECK(flat.theta()[2] > 0.5);
  CHECK(std::fabs(prior.theta()[1]) < 0.1);
  CHECK(std::fabs(prior.theta()[2]) < 0.03);
}

TEST_CASE("estimation: the alpha-beta-gamma filter follows a drifting clock") {
  // x(t) = 1e-6 + 2e-9 t + 1e-12 t^2 / 2 (s), measured with 1 ns noise each second.
  // theta = 0.99: a memory of about 100 samples, so 1 ns of noise leaves about 1e-12 in
  // frequency and 1e-14 in drift.
  auto abg = abg_filter::fading_memory(0.99, 1.0);
  abg.init(0.0);
  rng r{9};
  double err = 0;
  for (int k = 1; k <= 20000; ++k) {
    const double t = k;
    const double x = 1e-6 + 2e-9 * t + 1e-12 * t * t / 2;
    abg.update(x + 1e-9 * r.normal());
    if (k > 10000)
      err = std::fmax(err, std::fabs(abg.frequency() - (2e-9 + 1e-12 * t)));
  }
  CHECK(err < 1e-11); // a third-order filter has no lag on a quadratic
  CHECK(std::fabs(abg.drift() - 1e-12) < 1e-13);
}
