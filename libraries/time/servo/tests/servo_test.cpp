#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#include <vtr/servo/actuator.hpp>
#include <vtr/servo/pi.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::servo;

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

// An oscillator with fractional frequency offset y0 steered by u: its phase error
// (reference minus local, s) grows by (y0 + u) tau each step; the loop drives it to 0.
struct plant {
  double phase = 0.0;
  double y0;
  void step(double u, double tau) { phase += (y0 + u) * tau; }
};
} // namespace

TEST_CASE("servo: a PI loop removes a frequency offset and settles in its time constant") {
  const double t_c = 100.0;
  pi_controller pi(pi_gains::from_time_constant(t_c), -1e-6, 1e-6, 1e-6);
  plant p{1e-6 * 0.0 + 5e-9, 5e-9};
  p.phase = 0.0;
  for (int k = 0; k < 2000; ++k) {
    const double u = pi.update(-p.phase, 1.0);
    p.step(u, 1.0);
  }
  // After 20 time constants the transient (about y0 T = 5e-7 s at its peak) has decayed
  // by exp(-zeta 20) = 7e-7.
  CHECK(std::fabs(p.phase) < 1e-12);            // locked: phase error gone
  CHECK(std::fabs(pi.output() + 5e-9) < 5e-14); // the integrator holds -y0
  // Settling: a 1 us phase step decays to under 5% in about 5 time constants.
  p.phase = 1e-6;
  double at_5t = 0;
  for (int k = 0; k < 1000; ++k) {
    p.step(pi.update(-p.phase, 1.0), 1.0);
    if (k == 5 * 100)
      at_5t = std::fabs(p.phase);
  }
  CHECK(at_5t < 0.05e-6);
  CHECK(std::fabs(p.phase) < 1e-9);
}

TEST_CASE("servo: anti-windup keeps the integrator at what the actuator can do") {
  // The plant needs 2e-7 but the actuator is limited to 1e-7: the phase runs away, yet
  // the integrator stays bounded and the loop recovers at once when the limit is raised.
  pi_controller pi(pi_gains::from_time_constant(10.0), -1e-7, 1e-7, 1.0);
  plant p{0.0, 2e-7};
  for (int k = 0; k < 10000; ++k)
    p.step(pi.update(-p.phase, 1.0), 1.0);
  CHECK(pi.output() == -1e-7);
  CHECK(std::fabs(pi.integral()) < 1e-7 + pi.gains().kp * std::fabs(p.phase) + 1e-20);
  // 1e-3 s of phase ran away. With the limit raised, the loop pulls it back at the new
  // limit at once (no integrator to unwind) and then locks.
  pi.set_limits(-1e-6, 1e-6, 1.0);
  const double before = p.phase;
  p.step(pi.update(-p.phase, 1.0), 1.0);
  CHECK(pi.output() == -1e-6);
  CHECK(p.phase < before);
  for (int k = 0; k < 5000; ++k)
    p.step(pi.update(-p.phase, 1.0), 1.0);
  CHECK(std::fabs(p.phase) < 1e-9);
  CHECK(std::fabs(pi.output() + 2e-7) < 1e-10);
}

TEST_CASE("servo: slew limits and bumpless gain changes") {
  pi_controller pi(pi_gains::from_time_constant(10.0), -1.0, 1.0, 1e-9);
  double last = 0;
  for (int k = 0; k < 100; ++k) {
    const double u = pi.update(1e-3, 1.0);
    CHECK(std::fabs(u - last) <= 1e-9 * (1 + 1e-12));
    last = u;
  }
  pi_controller b(pi_gains::from_time_constant(10.0), -1.0, 1.0, 1.0);
  for (int k = 0; k < 50; ++k)
    b.update(1e-6, 1.0);
  const double before = b.output();
  b.set_gains(pi_gains::from_time_constant(1000.0), 1e-6);
  CHECK(std::fabs(b.update(1e-6, 0.0) - before) < 1e-18); // same error, no jump
  b.set_output(0.25, 0.0);
  CHECK(b.update(0.0, 0.0) == 0.25);
  rate_limiter rl(2.0);
  CHECK(rl.step(10.0, 1.0) == 2.0);
  CHECK(rl.step(10.0, 1.0) == 4.0);
  CHECK(rl.step(3.0, 1.0) == 3.0);
}

TEST_CASE("servo: sigma-delta averages are exact and its error stays bounded") {
  for (unsigned order = 1; order <= 2; ++order) {
    sigma_delta<1> s1(0, 1 << 20, 16);
    sigma_delta<2> s2(0, 1 << 20, 16);
    const std::int64_t request = (std::int64_t{1000} << 16) + 12345; // 1000.188...
    std::int64_t sum = 0;
    for (int k = 1; k <= 4096; ++k) {
      sum += order == 1 ? s1.next(request) : s2.next(request);
      // sum - k * request / 2^16 stays within two codes at every step.
      const double err = static_cast<double>(sum) - k * (static_cast<double>(request) / 65536.0);
      REQUIRE(std::fabs(err) <= 2.0);
    }
  }
  // Saturation: a request beyond the range gives the limit, and after it returns the
  // first codes are already right (no windup).
  sigma_delta<2> s(0, 100, 8);
  for (int k = 0; k < 1000; ++k)
    CHECK_EQ(s.next(std::int64_t{500} << 8), 100);
  CHECK_EQ(s.next(std::int64_t{50} << 8), 50);
  CHECK_EQ(s.next(std::int64_t{50} << 8), 50);
  CHECK_EQ(s.next(-(std::int64_t{7} << 8)), 0);
}

TEST_CASE("servo: second-order sigma-delta shapes its noise away from low frequencies") {
  // The quantization error out - request, filtered by a double boxcar of length L (a
  // CIC^2 low-pass, like an oscillator and loop averaging the codes): order 1 leaves an
  // error falling as L^-1.5, order 2 as L^-2.
  rng r{1};
  sigma_delta<1> s1(-1000, 1000, 16);
  sigma_delta<2> s2(-1000, 1000, 16);
  const int n = 1 << 16, len = 64;
  std::vector<double> err1(n), err2(n);
  double level = 0;
  for (int k = 0; k < n; ++k) {
    level += 1e-3 * r.normal();
    const auto req = static_cast<std::int64_t>(std::llround((3.3 + level) * 65536.0));
    const double want = static_cast<double>(req) / 65536.0;
    err1[k] = static_cast<double>(s1.next(req)) - want;
    err2[k] = static_cast<double>(s2.next(req)) - want;
  }
  auto cic2_rms = [&](const std::vector<double>& e) {
    std::vector<double> b1(n, 0.0);
    double acc = 0;
    for (int k = 0; k < n; ++k) {
      acc += e[k] - (k >= len ? e[k - len] : 0.0);
      b1[k] = acc / len;
    }
    double sq = 0;
    int cnt = 0;
    acc = 0;
    for (int k = 0; k < n; ++k) {
      acc += b1[k] - (k >= len ? b1[k - len] : 0.0);
      if (k >= 2 * len) {
        sq += (acc / len) * (acc / len);
        ++cnt;
      }
    }
    return std::sqrt(sq / cnt);
  };
  const double r1 = cic2_rms(err1), r2 = cic2_rms(err2);
  CHECK(r2 < 0.5 * r1);
  CHECK(r1 < 0.05); // both far below one code after filtering
}

TEST_CASE("servo: the EFC model learns a nonlinear tuning curve and inverts it") {
  // True EFC: y = 3e-9 + 6e-8 u + 4e-9 u^2 over a 20-bit DAC, measured with 1e-11 noise.
  const std::int64_t lo = 0, hi = (1 << 20) - 1;
  efc_model m(lo, hi, 5e-8); // the prior pull is 20% off
  rng r{2};
  auto truth = [&](double code) {
    const double u = m.normalized(code);
    return 3e-9 + 6e-8 * u + 4e-9 * u * u;
  };
  for (int k = 0; k < 2000; ++k) {
    const double code = static_cast<double>(r.next() % (1 << 20));
    m.learn(code, truth(code) + 1e-11 * r.normal());
  }
  CHECK(std::fabs(m.coefficients()[1] - 6e-8) < 1e-11);
  CHECK(std::fabs(m.coefficients()[2] - 4e-9) < 2e-11);
  for (const double y : {-4e-8, 0.0, 1e-9, 3e-8}) {
    const double code = m.inverse(y);
    CHECK(std::fabs(truth(code) - y) < 3e-12);
  }
  CHECK(m.inverse(1.0) == static_cast<double>(hi)); // out of range: clamped
}

// Review NM-11: two codes cannot separate c0 from c2; with a flat prior the level spilled
// onto the curvature (c2 = 1.9e-9 learned from a linear EFC, 3.7% gain error at full
// scale).
TEST_CASE("servo: the EFC model learns no curvature from two codes") {
  const std::int64_t lo = 0, hi = (1 << 20) - 1;
  efc_model m(lo, hi, 8e-8); // the prior pull is 20% low
  const double mid = 0.5 * hi, half = 0.5 * hi;
  for (int k = 0; k < 2; ++k) // two holds, as efc_calibration makes them
    for (const double u : {-0.25, 0.25})
      m.learn(mid + u * half, 3e-8 + 1e-7 * u);
  std::printf("two codes: c2 %.3g, gain at full scale %.4g of the truth\n", m.coefficients()[2],
              m.gain_per_code(hi) * half / 1e-7);
  CHECK(std::fabs(m.coefficients()[2]) < 1e-11);
  CHECK(std::fabs(m.gain_per_code(hi) * half / 1e-7 - 1) < 1e-3);
  CHECK(std::fabs(m.frequency(hi) - 1.3e-7) < 1e-10);
}

// A gain measured at one code (gpsdo::efc_dither's) sets the slope there; the curvature
// and the mid-scale frequency stay; a non-finite gain changes nothing.
TEST_CASE("servo: the EFC model takes a measured gain at a code") {
  const std::int64_t lo = 0, hi = (1 << 20) - 1;
  efc_model m(lo, hi, 8e-8); // the prior pull is 20% low
  const double half = 0.5 * hi, mid = 0.5 * hi, at = mid - 0.3 * half;
  for (const double u : {-0.8, -0.2, 0.4, 0.9}) // some curvature first
    m.learn(mid + u * half, 3e-9 + 8e-8 * u + 4e-9 * u * u);
  const auto before = m.coefficients();
  const double truth = 1.1e-7 / half; // per code
  m.set_gain(at, truth);
  CHECK(std::fabs(m.gain_per_code(at) / truth - 1) < 1e-12);
  CHECK_EQ(m.coefficients()[2], before[2]);
  CHECK_EQ(m.coefficients()[0], before[0]);
  m.set_gain(at, std::nan(""));
  CHECK(std::fabs(m.gain_per_code(at) / truth - 1) < 1e-12);
}

// Decision 0249: a loop that is right keeps its knob still. Three days of one measurement a
// second at one setting are 259200 of them; they say nothing about the slope, and it must
// be there on the day that the knob has to move.
TEST_CASE("servo: the EFC model keeps its slope through three days at one setting") {
  double worst_slope = 0, worst_level = 0;
  for (std::uint64_t seed = 1; seed <= 9; ++seed) {
    rng r{seed};
    efc_model m(0, 65535, 1e-6);
    // 1.3 ppm of pull, 0.2 high, a little curved, aging 1 ppb a day; 0.01 ppm of noise.
    auto truth = [&](double code, double days) {
      const double u = m.normalized(code);
      return 0.2e-6 + 1.3e-6 * u + 0.05e-6 * u * u + 1e-9 * days;
    };
    for (const double code : {8000, 20000, 32000, 44000, 56000})
      m.learn(code, truth(code, 0) + 1e-8 * r.normal());
    constexpr double at = 45000;
    for (int second = 1; second <= 3 * 86400; ++second)
      m.learn(at, truth(at, second / 86400.0) + 1e-8 * r.normal());
    const double slope = (truth(at + 1, 0) - truth(at - 1, 0)) / 2;
    worst_slope = std::fmax(worst_slope, std::fabs(m.gain_per_code(at) / slope - 1));
    worst_level = std::fmax(worst_level, std::fabs(m.frequency(at) - truth(at, 3)));
  }
  std::printf("three days at one setting: slope within %.3f, level within %.2f ppb\n", worst_slope,
              worst_level * 1e9);
  CHECK(worst_slope < 0.05); // what five measurements at the start can tell
  CHECK(worst_level < 1e-9); // and the aging was followed
}

TEST_CASE("servo: the EFC model learns nothing from a number that is not finite") {
  efc_model m(0, 65535, 1e-6);
  m.learn(20000, 1e-7);
  const auto before = m.coefficients();
  m.learn(30000, std::nan(""));
  m.learn(std::nan(""), 1e-7);
  m.learn(30000, HUGE_VAL);
  m.learn(-HUGE_VAL, 1e-7);
  for (std::size_t i = 0; i < 3; ++i)
    CHECK_EQ(m.coefficients()[i], before[i]);
  m.learn(30000, 1e-7); // and the next good one is learned from
  CHECK(m.coefficients()[0] != before[0]);
  CHECK(std::isfinite(m.gain_per_code(30000)));
}

TEST_CASE("servo: the NCO actuator realizes a frequency far finer than one addend step") {
  nco_actuator nco(0x80000000u); // resolution 2^-31 = 4.7e-10
  const double y = 1.234567e-11; // 1/38 of a step
  double sum = 0;
  const int n = 100000;
  for (int k = 0; k < n; ++k) {
    nco.addend(y);
    sum += nco.realized();
  }
  CHECK(std::fabs(sum / n - y) < 2 * nco.resolution() / n + 1e-16);
}

// Review NM-8: the conversion to int64 was unchecked (UB; on x86 addend 0, a stopped
// clock, for NaN and for large positive requests), and one NaN latched the PI loop.
TEST_CASE("servo: the NCO saturates out-of-range requests and holds through NaN") {
  nco_actuator nco(0x80000000u);
  CHECK(nco.addend(std::nan("")) == 0x80000000u); // nothing before it: the nominal addend
  CHECK(nco.addend(1000.0) == 0xffffffffu);
  CHECK(nco.addend(1e12) == 0xffffffffu);
  CHECK(nco.addend(std::nan("")) == 0xffffffffu); // held
  CHECK(nco.addend(-1e12) == 0u);
  CHECK(nco.addend(-std::numeric_limits<double>::infinity()) == 0u); // held
  const std::uint32_t a = nco.addend(1e-6);
  CHECK(a > 0x80000000u && a < 0x80000000u + 4000u);
}

TEST_CASE("servo: the PI controller holds its output through a non-finite error") {
  pi_controller pi(pi_gains::from_time_constant(10.0), -1e-6, 1e-6, 1e-7);
  const double u1 = pi.update(1e-9, 1.0);
  const double i1 = pi.integral();
  CHECK(pi.update(std::nan(""), 1.0) == u1);
  CHECK(pi.update(std::numeric_limits<double>::infinity(), 1.0) == u1);
  CHECK(pi.update(1e-9, std::nan("")) == u1);
  CHECK(pi.integral() == i1);
  CHECK(std::isfinite(pi.update(1e-9, 1.0)));
}

TEST_CASE("servo: learned feed-forward finds a temperature coefficient") {
  learned_feedforward<2> ff;
  rng r{3};
  for (int k = 0; k < 3000; ++k) {
    const double temp = 25.0 + 10.0 * std::sin(k * 0.01);
    const double residual = 2e-11 * (temp - 25.0) + 1e-13 * r.normal();
    ff.learn(vtr::linalg::vector<2>{{1.0, temp - 25.0}}, residual);
  }
  CHECK(std::fabs(ff.coefficients()[1] - 2e-11) < 1e-13);
  CHECK(std::fabs(ff.predict(vtr::linalg::vector<2>{{1.0, 5.0}}) - 1e-10) < 1e-12);
}
