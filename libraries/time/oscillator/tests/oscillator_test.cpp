// Oscillator support against a simulated PPS (clocksim, fixed seeds): windowed stability
// per oscillator, the choice of the best one per averaging time, the model of offset,
// aging and temperature, and the disciplining loop's lock time and jitter (decision
// 0058's bounds) with PPS jitter and dropouts.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string_view>
#include <vector>

#include <vtr/clocksim/clocksim.hpp>
#include <vtr/gpsdo/discipline.hpp>
#include <vtr/oscillator/model.hpp>
#include <vtr/oscillator/statistics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
// Two oscillators of opposite character: A quiet at short times (white FM 1e-12 at 1 s)
// but wandering (random-walk FM), B noisier at 1 s (1e-10) but steady.
clocksim::oscillator_params quiet_short() {
  clocksim::oscillator_params p;
  p.y0 = 1e-8;
  p.noise = {0.0, 1e-24, 1e-22, 0.0};
  return p;
}
clocksim::oscillator_params steady_long() {
  clocksim::oscillator_params p;
  p.y0 = -2e-8;
  p.noise = {0.0, 1e-20, 1e-32, 0.0};
  return p;
}

std::int64_t ps(double s) { return std::llround(s * 1e12); }

// Phase of an oscillator against a PPS with white jitter `jitter` (s) each second.
struct pps_rig {
  clocksim::oscillator osc;
  clocksim::normal_source n;
  double jitter;
  pps_rig(const clocksim::oscillator_params& p, std::uint64_t seed, double j)
      : osc(p, seed), n(seed + 1000), jitter(j) {}
  double next() {
    osc.step(1.0);
    return osc.phase() + jitter * n.normal();
  }
};
} // namespace

TEST_CASE("oscillator: windowed ADEV against PPS tells two oscillators apart at each tau") {
  oscillator::pps_statistics<10, 2048> a, b;
  pps_rig ra(quiet_short(), 1, 1e-13), rb(steady_long(), 2, 1e-13);
  for (int k = 0; k < 6000; ++k) {
    a.push(ps(ra.next()));
    b.push(ps(rb.next()));
  }
  // At 1 s: A's white FM 1e-12 against B's 1e-10.
  CHECK(*a.adev(0) < *b.adev(0) / 10);
  // At 512 s A's random walk (sqrt(1e-22 * 512 / 3) = 1.3e-10) is above B's white FM
  // (1e-10 / sqrt(512) = 4.4e-12).
  CHECK(*a.adev(9) > *b.adev(9) * 5);
  // White FM: ADEV(1 s) = sqrt(q1) within the estimate's spread (2048 terms: about 3%).
  CHECK(std::fabs(*b.adev(0) / 1e-10 - 1) < 0.1);
  // TDEV and TIE are reported in seconds; MDEV below ADEV for white FM.
  CHECK(*b.mdev(0) <= *b.adev(0) * 1.0001);
  CHECK(*b.tdev(3) > 0 && *b.tie(0) > 0);
}

TEST_CASE("oscillator: the selector picks the best for the averaging time, with hysteresis") {
  oscillator::pps_statistics<10, 2048> a, b;
  pps_rig ra(quiet_short(), 3, 1e-13), rb(steady_long(), 4, 1e-13);
  for (int k = 0; k < 6000; ++k) {
    a.push(ps(ra.next()));
    b.push(ps(rb.next()));
  }
  const std::array<const oscillator::pps_statistics<10, 2048>*, 2> both{&a, &b};
  oscillator::selector short_tau, long_tau;
  CHECK_EQ(short_tau.choose(both, 0), 0);
  CHECK_EQ(long_tau.choose(both, 9), 1);
  // Equal oscillators within the margin: the first choice is kept.
  oscillator::pps_statistics<4, 512> c, d;
  pps_rig rc(steady_long(), 5, 1e-13), rd(steady_long(), 6, 1e-13);
  const std::array<const oscillator::pps_statistics<4, 512>*, 2> twins{&c, &d};
  oscillator::selector s;
  int first = -1;
  for (int k = 0; k < 4000; ++k) {
    c.push(ps(rc.next()));
    d.push(ps(rd.next()));
    if (k >= 600) {
      const int chosen = s.choose(twins, 0);
      if (first < 0)
        first = chosen;
    }
  }
  CHECK(first >= 0);
  CHECK_EQ(s.switches(), 1u); // the first choice only
  // Without enough terms nothing is chosen.
  oscillator::pps_statistics<4, 512> e;
  const std::array<const oscillator::pps_statistics<4, 512>*, 1> lone{&e};
  oscillator::selector none;
  CHECK_EQ(none.choose(lone, 0), -1);
}

TEST_CASE("oscillator: a PPS dropout restarts the windows instead of bridging the gap") {
  oscillator::pps_statistics<4, 256> s;
  pps_rig r(steady_long(), 7, 1e-12);
  for (int k = 0; k < 400; ++k)
    s.push(ps(r.next()));
  CHECK_EQ(s.terms(0), 256u);
  s.gap();
  for (int k = 0; k < 2; ++k) // a 10 us jump across the gap would dominate if bridged
    s.push(ps(r.next() + 1e-5));
  CHECK_EQ(s.gaps(), 1u);
  CHECK(!s.adev(0).has_value()); // two samples: no second difference yet
  s.push(ps(r.next() + 1e-5));
  CHECK_EQ(s.terms(0), 1u);
  CHECK(*s.adev(0) < 1e-9);
}

// P13T-8, the limit decision 0058 states: with one pulse in 200 missing, ADEV is
// reported up to factor 2^6 (129 consecutive pulses) and never at 2^7 (257).
TEST_CASE("oscillator: dropouts every 200 pulses bound the reported averaging time at 64 s") {
  oscillator::pps_statistics<8, 4096> s;
  pps_rig r(steady_long(), 9, 1e-12);
  for (int k = 0; k < 1990; ++k) { // ends 190 pulses after the last dropout
    const double x = r.next();
    if (k % 200 == 199)
      s.gap();
    else
      s.push(ps(x));
  }
  CHECK(s.adev(6).has_value());
  CHECK(!s.adev(7).has_value());
}

TEST_CASE("oscillator: statistics export four telemetry groups per oscillator") {
  oscillator::pps_statistics<3, 64> s;
  pps_rig r(steady_long(), 8, 1e-12);
  for (int k = 0; k < 100; ++k)
    s.push(ps(r.next()));
  oscillator::reports rep("ocxo", s);
  std::size_t metrics = 0;
  bool named = false;
  const auto emit = [&](std::string_view group, std::span<const telemetry::metric> ms) {
    CHECK(group == "ocxo");
    metrics += ms.size();
    for (const auto& m : ms)
      named = named || m.name == std::string_view("tdev_ps_m4");
  };
  rep.adev(emit);
  rep.mdev(emit);
  rep.tdev(emit);
  rep.tie(emit);
  CHECK_EQ(metrics, 24u);
  CHECK(named);
}

TEST_CASE("oscillator: the model separates aging from a temperature coefficient") {
  // Aging 2e-15/s and 3e-10/K, a +-2 K swing over six hours, then 3 days flat.
  clocksim::oscillator_params p;
  p.y0 = 5e-9;
  p.drift = 2e-15;
  p.temp_coeff = 3e-10;
  p.temp_ref = 25.0;
  p.noise = {0.0, 1e-24, 1e-32, 0.0};
  clocksim::oscillator osc(p, 9);
  clocksim::normal_source n(10);
  oscillator::model_config mc;
  mc.phase_noise = 2e-9;
  oscillator::model m(mc);
  const double pi = 3.141592653589793;
  for (int k = 0; k < 4 * 86400; ++k) {
    const double t = k;
    const double temp = k < 86400 ? 25.0 + 2.0 * std::sin(2 * pi * t / 21600.0) : 25.0;
    osc.step(1.0, temp);
    m.pulse(t + 1, osc.phase() + 2e-9 * n.normal(), temp);
  }
  CHECK(std::fabs(m.drift() / 2e-15 - 1) < 0.05);
  CHECK(std::fabs(m.tempco() / 3e-10 - 1) < 0.05);
  CHECK(std::fabs(m.frequency(4 * 86400.0, 25.0) - osc.frequency()) < 2e-12);
}

TEST_CASE("oscillator: at a constant temperature aging is not learned as a tempco") {
  clocksim::oscillator_params p;
  p.y0 = 5e-9;
  p.drift = 3e-15;
  p.noise = {0.0, 1e-24, 1e-32, 0.0};
  clocksim::oscillator osc(p, 11);
  clocksim::normal_source n(12);
  oscillator::model m;
  for (int k = 0; k < 6 * 86400; ++k) {
    osc.step(1.0, 30.0);
    m.pulse(k + 1.0, osc.phase() + 2e-9 * n.normal(), 30.0);
  }
  CHECK(std::fabs(m.drift() / 3e-15 - 1) < 0.05);
  // The temperature never moved: whatever the regression puts in the tempco direction
  // is the constant (30 - 25) K, shared with y0; predicted frequency stays right.
  CHECK(std::fabs(m.frequency(6 * 86400.0, 30.0) - osc.frequency()) < 2e-12);
}

namespace {
// The disciplining loop (gpsdo::discipline) on an oscillator steered like an NCO, against
// a PPS with white jitter and dropouts; the true time error of the output each second.
struct loop_rig {
  clocksim::oscillator osc;
  clocksim::normal_source n;
  gpsdo::discipline disc;
  double jitter, steer = 0.0, steer_phase = 0.0;
  std::int64_t k = 0;
  loop_rig(const clocksim::oscillator_params& p, const gpsdo::discipline_config& c, double j,
           std::uint64_t seed)
      : osc(p, seed), n(seed + 7), disc(c), jitter(j) {}
  gpsdo::discipline_output step(bool dropout) {
    osc.step(1.0);
    steer_phase += steer;
    gpsdo::phase_sample s;
    if (!dropout) {
      s.valid = true;
      s.second = k;
      s.phase = osc.phase() + steer_phase + jitter * n.normal();
    }
    const auto out = disc.update(s);
    steer += out.request;
    disc.applied(out.request);
    ++k;
    return out;
  }
  double true_error() const { return osc.phase() + steer_phase + disc.output_offset(); }
};
} // namespace

TEST_CASE("oscillator: the PPS loop locks an OCXO within its bound and holds it (decision 0058)") {
  clocksim::oscillator_params p;
  p.y0 = 3e-8;
  p.drift = 1e-15;
  p.noise = {0.0, 1e-24, 1e-30, 0.0};
  p.flicker_fm = 5e-13;
  gpsdo::discipline_config c;
  c.ocxo = {0.0, 1e-24, 1e-27, 1e-36};
  c.measurement_variance = 9e-18;
  c.max_steer = 1e-6;
  // Decision 0058's bounds, tightened to what is measured (review P13T-9): seeds 21 to 28
  // locked at 1134 to 1200 s, held 0.14 to 0.69 ns rms and an ADEV(128 s) of 3.0e-13 to
  // 5.7e-12; the bounds are the largest with a margin of 1.25 to 1.5. These two hold the
  // largest rms (23) and ADEV (22) of the eight; the others cost run time and add
  // nothing.
  for (std::uint64_t seed : {22, 23}) {
    loop_rig r(p, c, 3e-9, seed);
    int lock_at = -1;
    std::vector<double> te;
    oscillator::pps_statistics<8, 4096> out_stats; // the disciplined output against truth
    for (int k = 0; k < 4 * 3600; ++k) {
      // Dropouts: one pulse in 200 missing, and a 30 s outage at 2 h.
      const bool drop = (k % 200 == 199) || (k >= 7200 && k < 7230);
      const auto o = r.step(drop);
      if (lock_at < 0 && o.m == gpsdo::mode::lock)
        lock_at = k;
      if (k >= 3600) {
        te.push_back(r.true_error());
        out_stats.push(ps(r.true_error()));
      }
    }
    double s2 = 0;
    for (double x : te)
      s2 += x * x;
    const double rms = std::sqrt(s2 / static_cast<double>(te.size()));
    std::printf("OCXO loop, seed %llu: lock at %d s, rms time error %.2f ns after 1 h, "
                "ADEV(1 s) %.2e, ADEV(128 s) %.2e\n",
                static_cast<unsigned long long>(seed), lock_at, rms * 1e9, *out_stats.adev(0),
                *out_stats.adev(7));
    CHECK(lock_at >= 0 && lock_at <= 1500); // decision 0058: lock within 25 minutes
    CHECK(rms < 1e-9);                      // rms in lock
    CHECK(*out_stats.adev(7) < 8e-12);      // the output at 128 s
  }
}
