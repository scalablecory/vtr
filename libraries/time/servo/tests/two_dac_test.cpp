// The two-DAC actuator against a model of the HAT's control voltage: a coarse DAC behind a
// first-order filter plus a fast fine DAC, with the true ratio, filter time constant and
// fine gain set apart from the actuator's nominal ones.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>

#include <vtr/clocksim/clocksim.hpp>
#include <vtr/servo/pi.hpp>
#include <vtr/servo/two_dac.hpp>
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

// The HAT's numbers: 16-bit coarse DAC over 4 V, 16-bit fine DAC over 40 mV, an OCXO of
// 1 ppm/V. One fine code is 6.1e-13, one coarse code 100 fine codes.
constexpr double fine_gain = 40e-3 / 65536 * 1e-6;
constexpr double half = 32767.5;

two_dac_config hat_config() {
  two_dac_config c;
  c.coarse_min = 0;
  c.coarse_max = 65535;
  c.coarse_start = 32768;
  c.fine_min = 0;
  c.fine_max = 65535;
  c.fine_gain = fine_gain;
  c.ratio = 100.0;
  c.ratio_sigma = 1.0;
  c.tau_coarse = 100.0;
  c.tau_uncertainty = 0.0;
  c.margin = 0.25;
  c.excursion_bound = 1e-11;
  c.window = 500.0;
  c.max_coarse_step = 64;
  return c;
}

// The pin: frequency = g ((fine - mid) + r (coarse at the pin - coarse at start)), the
// coarse code reaching the pin through a first-order filter of time constant tau.
struct pin {
  double g, r, tau;
  double c_ref, c_pin;
  // Mean frequency over dt with the codes held (exact for the filter).
  double interval(std::int64_t coarse, std::int64_t fine, double dt) {
    double w = 0, e = 0;
    if (tau > 0) {
      e = std::exp(-dt / tau);
      w = -std::expm1(-dt / tau) / (dt / tau);
    }
    const auto c = static_cast<double>(coarse);
    const double c_avg = c + (c_pin - c) * w;
    c_pin = c + (c_pin - c) * e;
    return g * ((static_cast<double>(fine) - half) + r * (c_avg - c_ref));
  }
};

pin hat_pin(double r_true, double tau_true, double gain_scale = 1.0) {
  return {fine_gain * gain_scale, r_true, tau_true, 32768.0, 32768.0};
}

// Open loop: a constant request held through recentring. Records the error of the
// frequency averaged over each interval, its integral (phase), and the error's change
// across each step, from the mean over the 100 s before one step to the mean over the
// 100 s before the next (the window is five filter time constants, so a step's transient
// has settled).
struct open_loop {
  double max_phase = 0, max_sub = 0, max_jump = 0, first_jump = 0, last_jump = 0;
  int jumps = 0;
};

template <unsigned O>
open_loop run_open_loop(two_dac_actuator<O>& a, pin& p, double y, int seconds, bool learn,
                        int substeps = 1, double noise = 0.0, std::uint64_t seed = 1) {
  open_loop r;
  rng g{seed};
  double phase = 0, before = 0;
  bool have_before = false;
  int n_recent = 0;
  std::uint64_t steps = a.steps();
  double hist[100] = {};
  for (int k = 0; k < seconds; ++k) {
    const auto codes = a.update(y, 1.0);
    if (a.steps() != steps) { // a step was taken at this update
      steps = a.steps();
      double m = 0;
      for (const double h : hist)
        m += h;
      m /= 100;
      if (have_before && n_recent >= 100) {
        const double jump = std::fabs(m - before);
        r.max_jump = std::fmax(r.max_jump, jump);
        if (r.jumps == 0)
          r.first_jump = jump;
        r.last_jump = jump;
        ++r.jumps;
      }
      before = m;
      have_before = true;
      n_recent = 0;
    }
    double f = 0;
    for (int s = 0; s < substeps; ++s) {
      const double fs = p.interval(codes.coarse, codes.fine, 1.0 / substeps);
      r.max_sub = std::fmax(r.max_sub, std::fabs(fs - y));
      f += fs / substeps;
    }
    phase += f - y;
    r.max_phase = std::fmax(r.max_phase, std::fabs(phase));
    hist[k % 100] = f - y;
    ++n_recent;
    if (learn)
      a.observe(f + noise * g.normal());
  }
  return r;
}
} // namespace

TEST_CASE("two-DAC: frequency is continuous across recentring with the exact ratio") {
  // The request needs the fine DAC at 0.8 of its half-span, past the 0.75 trigger: the
  // coarse DAC walks 262 codes up in bounded steps while the frequency stays put.
  two_dac_actuator a(hat_config());
  pin p = hat_pin(100.0, 100.0);
  const double y = 0.8 * half * fine_gain;
  const auto r = run_open_loop(a, p, y, 60000, false, 4);
  std::printf("exact ratio: %llu steps, coarse %lld, fine offset %.1f, max |phase| %.3g s, "
              "max sub-interval error %.3g, max step jump %.3g\n",
              static_cast<unsigned long long>(a.steps()), static_cast<long long>(a.last().coarse),
              a.fine_offset(), r.max_phase, r.max_sub, r.max_jump);
  CHECK(a.steps() > 10);
  CHECK(std::fabs(a.fine_offset()) < 100.0); // recentred to within one coarse step
  CHECK(a.last().coarse > 32768 + 250);
  // The phase is that of the sigma-delta alone: its running sum is within two fine codes
  // of the request (1.2e-12 s at 1 s intervals); the jumps are dither noise.
  CHECK(r.max_phase < 2.5 * fine_gain);
  CHECK(r.max_jump < 0.2 * fine_gain);
  // Within an interval: one code of dither plus the step's slope in its first interval,
  // which the step size keeps inside the bound.
  CHECK(r.max_sub < 1e-11 + fine_gain);
}

TEST_CASE("two-DAC: a 1% ratio error moves the frequency by at most the bound per step") {
  // The true ratio is 101, the prior 100 +/- 1 (k_sigma 3 and a 10% fine gain margin:
  // 2.0e-12 a code, so steps of 4 codes, 2.4e-12 of actual error each). Without
  // measurements the error is never learned.
  two_dac_actuator a(hat_config());
  pin p = hat_pin(101.0, 100.0);
  const double y = 0.8 * half * fine_gain;
  CHECK_EQ(a.bounded_step(), 4);
  const auto r = run_open_loop(a, p, y, 40000, false);
  std::printf("1%% ratio error, not learned: %d jumps, max %.3g (bound %.3g, predicted %.3g)\n",
              r.jumps, r.max_jump, 1e-11, a.step_excursion(4));
  CHECK(r.jumps > 10);
  CHECK(r.max_jump <= a.step_excursion(a.bounded_step()));
  CHECK(r.max_jump > 2.0e-12); // the error is there: 4 codes x 1 x 6.1e-13
  CHECK(std::fabs(a.ratio() - 100.0) < 1e-12);
}

TEST_CASE("two-DAC: the ratio is learned from the first steps and later steps do not jump") {
  two_dac_actuator a(hat_config());
  pin p = hat_pin(101.0, 100.0);
  const double y = 0.8 * half * fine_gain;
  const auto r = run_open_loop(a, p, y, 40000, true, 10);
  std::printf("1%% ratio error, learned: ratio %.6f +/- %.2g after %llu fits; first jump %.3g, "
              "last %.3g, steps of %lld, max instantaneous error %.3g\n",
              a.ratio(), a.ratio_sigma(), static_cast<unsigned long long>(a.ratio_updates()),
              r.first_jump, r.last_jump, static_cast<long long>(a.bounded_step()), r.max_sub);
  CHECK(a.ratio_updates() >= 1);
  CHECK(std::fabs(a.ratio() - 101.0) < 1e-3);
  CHECK(r.first_jump <= 1e-11);
  CHECK(r.last_jump < 0.2 * fine_gain); // dither only
  // The ratio no longer limits the steps (4 codes before); the slope within the first
  // second does (0.5 fine codes a coarse code).
  CHECK(a.bounded_step() >= 25);
  CHECK(a.bounded_step() < 64);
  // Within the steps' first seconds the bigger steps stay within the bound (plus dither,
  // plus the first step's ratio error, which no loop removes here).
  CHECK(r.max_sub < 1e-11 + fine_gain + r.first_jump);
  CHECK(std::fabs(a.fine_offset()) < 101.0);
}

TEST_CASE("two-DAC: the fine path follows the coarse filter's exponential") {
  // A 40-code calibration step through a 100 s filter, sampled 20 times a second: with the
  // matching exponential the phase stays within the dither's, and the frequency leaves
  // the request only by the dither and the step's slope within its first second (with the
  // compensation stepped at once it would be off by up to 2.4e-9 for ~100 s).
  two_dac_actuator a(hat_config());
  pin p = hat_pin(100.0, 100.0);
  a.update(0.0, 1.0);
  CHECK(a.calibrate(40));
  const auto r = run_open_loop(a, p, 0.0, 1500, false, 20);
  std::printf("filter transient (40 codes): max |phase| %.3g s, max instantaneous error %.3g\n",
              r.max_phase, r.max_sub);
  CHECK_EQ(a.last().coarse, 32768 + 40);
  CHECK(r.max_phase < 2.5 * fine_gain);
  // In-interval error: one code of dither plus r dc g (dt / tau) / 2 = 1.2e-11.
  CHECK(r.max_sub < 100 * 40 * fine_gain * 0.005 + 1.1 * fine_gain);
}

TEST_CASE("two-DAC: a 10% filter time constant error stays within the bound") {
  // tau_uncertainty 0.1 sizes the steps (100 x (0.1 / e + 1 s / 200 s) = 4.2 fine codes of
  // excursion per coarse code, x 1.1 for the fine gain: steps of 3); the true filter is
  // 10% slower than modelled.
  two_dac_config c = hat_config();
  c.ratio_sigma = 0.0; // the ratio is known: only the filter is wrong
  c.tau_uncertainty = 0.1;
  two_dac_actuator a(c);
  pin p = hat_pin(100.0, 110.0);
  const double y = 0.8 * half * fine_gain;
  const auto r = run_open_loop(a, p, y, 40000, false, 10);
  std::printf("tau 10%% off: %d steps of %lld, max instantaneous error %.3g (bound %.3g)\n",
              r.jumps, static_cast<long long>(a.bounded_step()), r.max_sub, c.excursion_bound);
  CHECK_EQ(a.bounded_step(), 3);
  CHECK(r.jumps > 10);
  // The transient (peak 9e-12) plus up to one code of dither.
  CHECK(r.max_sub < c.excursion_bound + fine_gain);
  CHECK(r.max_sub > 5e-12); // the transient is there
}

TEST_CASE("two-DAC: the ratio is calibrated from noisy measurements with its uncertainty") {
  // Calibration steps of +/- 30 codes, frequency measured with 2e-12 white noise a second.
  // The uncertainty shrinks with each step, the estimate stays within 3 sigma of the
  // truth, and the excursion a recentring step may cause shrinks with it.
  two_dac_config c = hat_config();
  c.ratio_sigma = 2.0;
  c.window = 300.0;
  two_dac_actuator a(c);
  pin p = hat_pin(101.0, 100.0);
  const double before = a.step_excursion(1);
  double sigma_first = 0;
  rng g{7};
  for (int round = 0; round < 12; ++round) {
    a.update(0.0, 1.0);
    a.observe(p.interval(a.last().coarse, a.last().fine, 1.0) + 2e-12 * g.normal());
    REQUIRE(a.calibrate(round % 2 == 0 ? 30 : -30));
    for (int k = 0; k < 700 && a.recentring(); ++k) {
      const auto codes = a.update(0.0, 1.0);
      a.observe(p.interval(codes.coarse, codes.fine, 1.0) + 2e-12 * g.normal());
    }
    REQUIRE(!a.recentring());
    if (round == 0)
      sigma_first = a.ratio_sigma();
  }
  std::printf("calibrated: ratio %.4f +/- %.3g (first %.3g); excursion per code %.3g -> %.3g\n",
              a.ratio(), a.ratio_sigma(), sigma_first, before, a.step_excursion(1));
  CHECK_EQ(a.ratio_updates(), 12u);
  CHECK(sigma_first < 0.2);
  CHECK(a.ratio_sigma() < 0.5 * sigma_first);
  CHECK(std::fabs(a.ratio() - 101.0) < 3 * a.ratio_sigma());
  // What is left is mostly the step's slope within its first second (3.4e-13 a code).
  CHECK(a.step_excursion(1) < 0.2 * before);
}

TEST_CASE("two-DAC: a wrong fine gain only slows the ratio's convergence") {
  // The fine DAC's true gain is 5% above nominal: each estimate moves 1.05 of the way
  // (r_obs = r_used + 1.05 (r - r_used)), so the estimates still settle on the truth.
  two_dac_config c = hat_config();
  c.ratio_sigma = 3.0;
  c.window = 300.0;
  two_dac_actuator a(c);
  pin p = hat_pin(103.0, 100.0, 1.05);
  for (int round = 0; round < 6; ++round) {
    a.update(0.0, 1.0);
    a.observe(p.interval(a.last().coarse, a.last().fine, 1.0));
    REQUIRE(a.calibrate(round % 2 == 0 ? 20 : -20));
    for (int k = 0; k < 700 && a.recentring(); ++k) {
      const auto codes = a.update(0.0, 1.0);
      a.observe(p.interval(codes.coarse, codes.fine, 1.0));
    }
  }
  std::printf("fine gain 5%% off: ratio %.6f (truth 103)\n", a.ratio());
  CHECK(std::fabs(a.ratio() - 103.0) < 1e-3);
}

TEST_CASE("two-DAC: saturation is reported at both limits and codes never wrap") {
  two_dac_config c = hat_config();
  c.coarse_min = 0;
  c.coarse_max = 10;
  c.coarse_start = 8;
  c.fine_min = 0;
  c.fine_max = 1023;
  c.window = 5.0;
  c.tau_coarse = 2.0;
  c.ratio_sigma = 0.0;
  two_dac_actuator a(c);
  // Far above the range: the fine code clamps at once, the coarse code walks to its top.
  for (int k = 0; k < 200; ++k) {
    const auto codes = a.update(1.0, 1.0);
    REQUIRE(codes.coarse >= 0 && codes.coarse <= 10);
    REQUIRE(codes.fine >= 0 && codes.fine <= 1023);
    REQUIRE(codes.status == two_dac_status::saturated_high);
  }
  CHECK_EQ(a.last().coarse, 10);
  CHECK_EQ(a.last().fine, 1023);
  CHECK(!a.recentring()); // no room: no step pending
  CHECK(a.update(1e300, 1.0).fine == 1023);
  // A request inside the range is met at once (no windup in the sigma-delta).
  const auto span = a.range();
  const double y = span.hi - 100.5 * c.fine_gain;
  const auto in = a.update(y, 1.0);
  CHECK(in.status == two_dac_status::ok);
  CHECK(std::fabs(a.realized() - y) <= c.fine_gain);
  // Far below: the coarse code walks to 0 and stops there.
  for (int k = 0; k < 400; ++k) {
    const auto codes = a.update(-1.0, 1.0);
    REQUIRE(codes.coarse >= 0 && codes.coarse <= 10);
    REQUIRE(codes.fine >= 0 && codes.fine <= 1023);
    REQUIRE(codes.status == two_dac_status::saturated_low);
  }
  CHECK_EQ(a.last().coarse, 0);
  CHECK_EQ(a.last().fine, 0);
  CHECK(a.update(-std::numeric_limits<double>::infinity(), 1.0).fine == 0); // held
  CHECK_EQ(a.rejected_requests(), 1u);
  // A servo limited to range() keeps its integrator at what the actuator can give.
  pi_controller pi(pi_gains::from_time_constant(10.0), -1.0, 1.0, 1.0);
  for (int k = 0; k < 1000; ++k) {
    const auto lim = a.range();
    pi.set_limits(lim.lo, lim.hi, 1.0);
    a.update(pi.update(1e-3, 1.0), 1.0); // a phase error the actuator cannot remove
  }
  CHECK(pi.output() <= a.range().hi * (1 + 1e-12));
  CHECK(std::fabs(pi.integral() - (a.range().hi - pi.gains().kp * 1e-3)) < 1e-15);
}

TEST_CASE("two-DAC: a negative fine gain reports saturation on the request's side") {
  two_dac_config c = hat_config();
  c.fine_gain = -fine_gain;
  c.coarse_start = 65535; // no room to recentre upward in codes
  two_dac_actuator a(c);
  const auto hi = a.update(1.0, 1.0);
  CHECK(hi.status == two_dac_status::saturated_high);
  CHECK_EQ(hi.fine, 0); // a higher frequency is a lower code
  const auto lo = a.update(-1.0, 1.0);
  CHECK(lo.status == two_dac_status::saturated_low);
  CHECK_EQ(lo.fine, 65535);
  CHECK(a.range().lo < a.range().hi);
}

TEST_CASE("two-DAC: an invalid configuration holds the start codes") {
  two_dac_config c = hat_config();
  c.ratio = 0.0;
  two_dac_actuator a(c);
  CHECK(!a.configured());
  const auto codes = a.update(1e-9, 1.0);
  CHECK(codes.status == two_dac_status::invalid_config);
  CHECK_EQ(codes.coarse, 32768);
  CHECK_EQ(codes.fine, 32767);
  CHECK(!a.calibrate(5));
  // Each requirement on its own.
  auto bad = [](auto mutate) {
    two_dac_config b = hat_config();
    mutate(b);
    return !two_dac_actuator<1>::valid(b);
  };
  CHECK(two_dac_actuator<1>::valid(hat_config()));
  CHECK(bad([](two_dac_config& b) { b.coarse_start = 70000; }));
  CHECK(bad([](two_dac_config& b) { b.fine_max = b.fine_min; }));
  CHECK(bad([](two_dac_config& b) { b.fine_gain = 0.0; }));
  CHECK(bad([](two_dac_config& b) { b.fine_gain = std::nan(""); }));
  CHECK(bad([](two_dac_config& b) { b.ratio_sigma = -1.0; }));
  CHECK(bad([](two_dac_config& b) { b.tau_coarse = -1.0; }));
  CHECK(bad([](two_dac_config& b) { b.margin = 1.0; }));
  CHECK(bad([](two_dac_config& b) { b.excursion_bound = 0.0; }));
  CHECK(bad([](two_dac_config& b) { b.window = 0.0; }));
  CHECK(bad([](two_dac_config& b) { b.max_coarse_step = 0; }));
  CHECK(bad([](two_dac_config& b) { b.frac_bits = 31; }));
  CHECK(bad([](two_dac_config& b) { b.fine_max = std::int64_t{1} << 50; }));
  CHECK(bad([](two_dac_config& b) { b.ratio = 30000.0; })); // wider than the band
}

TEST_CASE("two-DAC: the fine DAC's dither averages to the request") {
  // A request of 1234.37 fine codes off mid-scale (inside the band: no recentring). The
  // running sum of the codes stays within two codes of the requests', the mean converges
  // as 1/n, and the codes stay next to the request (first order: the two neighbours).
  const double off = 1234.37;
  auto check = [&](auto& a, double spread) {
    double sum = 0, worst = 0, lo = 1e9, hi = -1e9;
    const int n = 20000;
    for (int k = 1; k <= n; ++k) {
      const auto codes = a.update(off * fine_gain, 1.0);
      const double d = static_cast<double>(codes.fine) - (half + off);
      sum += d;
      worst = std::fmax(worst, std::fabs(sum));
      lo = std::fmin(lo, d);
      hi = std::fmax(hi, d);
    }
    std::printf("dither: running error <= %.3f codes, mean %.2g, codes %+.2f..%+.2f\n", worst,
                sum / n, lo, hi);
    CHECK(worst <= 2.0);
    CHECK(std::fabs(sum / n) <= 2.0 / n);
    CHECK(lo >= -spread && hi <= spread);
    CHECK(a.steps() == 0u);
  };
  two_dac_actuator<1> a1(hat_config());
  check(a1, 1.0);
  two_dac_actuator<2> a2(hat_config());
  check(a2, 2.0);
}

TEST_CASE("two-DAC: non-finite measurements are refused and counted") {
  two_dac_actuator a(hat_config());
  CHECK(!a.observe(1e-9)); // idle: nothing to attribute it to
  a.update(0.0, 1.0);
  CHECK(a.calibrate(10));
  a.update(0.0, 1.0);
  CHECK(!a.observe(std::nan("")));
  CHECK_EQ(a.rejected_observations(), 1u);
  a.update(0.0, 1.0);
  CHECK(a.observe(1e-9));
  CHECK(!a.observe(1e-9)); // one per update
  CHECK(!a.calibrate(10)); // one at a time
}

// Closed loop: a PI servo (time constant 100 s) locks a simulated OCXO aging -2e-13/s
// whose fine DAC must sit at 0.7 of its half-span at the start, so the request crosses
// the trigger after a few thousand seconds and would leave the fine range without
// recentring. The pin model has a 1% ratio error and the true filter; the frequency is
// measured from the phase with 30 ps of white PM noise. The same oscillator (same seed and
// measurement noise) is run with an ideal continuous actuator; the phase difference
// between the two runs is what recentring and quantization cost.
TEST_CASE("two-DAC: closed-loop recentring does not disturb the phase beyond the bound") {
  vtr::clocksim::oscillator_params op;
  op.y0 = -0.7 * 20e-9;
  op.drift = -2e-13;
  op.noise = {0.0, 1e-24, 1e-30, 0.0};
  op.efc1 = 2e-6; // 1 ppm/V over 0 to 4 V: u = (V - 2) / 2
  op.efc2 = 5e-8; // 2.5% curvature at the ends
  op.code_min = 0;
  op.code_max = 4;
  const double vc = 4.0 / 65536;                       // coarse volts a code
  const double vf_true = 40e-3 / 65536 / 1.01;         // fine volts a code: ratio 101
  const double gain_ratio = vf_true / (40e-3 / 65536); // true over nominal fine gain
  two_dac_config c = hat_config();
  c.ratio_sigma = 2.0;
  c.window = 300.0;
  c.tau_uncertainty = 0.0;
  const double t_loop = 100.0;
  struct result {
    double max_phase_diff = 0;
    std::uint64_t steps = 0;
    bool saturated = false;
    double ratio = 0, ratio_sigma = 0;
  };
  auto run = [&] {
    vtr::clocksim::oscillator ideal(op, 21), two(op, 21);
    two_dac_actuator act(c);
    pi_controller pi_i(pi_gains::from_time_constant(t_loop), -1e-6, 1e-6, 1e-8);
    pi_controller pi_t(pi_gains::from_time_constant(t_loop), -1e-6, 1e-6, 1e-8);
    rng meas{22};
    double c_pin = 32768.0, last_meas_t = 0.0;
    result res;
    const int n = 30000;
    for (int k = 0; k < n; ++k) {
      const double noise = 30e-12 * meas.normal();
      // Ideal: the voltage the request asks for, at the same true fine gain.
      const double yi = pi_i.update(-(ideal.phase() + noise), 1.0);
      ideal.step(1.0, 25.0, 2.0 + yi / 1e-6 * gain_ratio);
      // Two DACs: codes through the pin model.
      const double meas_t = two.phase() + noise;
      if (k > 0)
        act.observe(meas_t - last_meas_t); // frequency over the last second
      last_meas_t = meas_t;
      const double yt = pi_t.update(-meas_t, 1.0);
      const auto codes = act.update(yt, 1.0);
      res.saturated |= codes.status != two_dac_status::ok;
      const double e = std::exp(-1.0 / c.tau_coarse);
      const double w = -std::expm1(-1.0 / c.tau_coarse) * c.tau_coarse;
      const auto cc = static_cast<double>(codes.coarse);
      const double c_avg = cc + (c_pin - cc) * w;
      c_pin = cc + (c_pin - cc) * e;
      two.step(1.0, 25.0, c_avg * vc + (static_cast<double>(codes.fine) - half) * vf_true);
      if (k > 1000) // both locked
        res.max_phase_diff = std::fmax(res.max_phase_diff, std::fabs(two.phase() - ideal.phase()));
    }
    res.steps = act.steps();
    res.ratio = act.ratio();
    res.ratio_sigma = act.ratio_sigma();
    return res;
  };
  const result r = run();
  std::printf("closed loop: %llu steps, max phase difference %.3g s (bound x T = %.3g s), "
              "ratio %.3f +/- %.3g, saturated %d\n",
              static_cast<unsigned long long>(r.steps), r.max_phase_diff,
              c.excursion_bound * t_loop, r.ratio, r.ratio_sigma, r.saturated ? 1 : 0);
  CHECK(r.steps > 20);
  CHECK(!r.saturated);
  // A frequency step d removed by a type-2 loop of time constant T (zeta 0.707) leaves a
  // phase error peaking below d T; each step is held to the bound, and steps are three
  // loop time constants apart.
  CHECK(r.max_phase_diff < c.excursion_bound * t_loop);
  CHECK(std::fabs(r.ratio - 101.0) < 3 * r.ratio_sigma);
}
