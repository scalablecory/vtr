// The GPSDO's algorithms against its simulated twin (clocksim): lock from a cold start,
// holdover and recovery, receivers with and without qErr, outliers, a GNSS step, the
// OCXO-TCXO ensemble's fault attribution, and the steering ledger.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#include <vtr/clocksim/clocksim.hpp>
#include <vtr/gpsdo/compensation.hpp>
#include <vtr/gpsdo/discipline.hpp>
#include <vtr/gpsdo/ensemble.hpp>
#include <vtr/gpsdo/pps.hpp>
#include <vtr/linalg/linalg.hpp>
#include <vtr/servo/actuator.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::gpsdo;

namespace {

constexpr std::uint64_t capture_hz = 240'000'000;

// An OCXO of the class the profile targets (illustrative values, not a datasheet):
// 3e-8 initial offset, a warm-up transient, 1e-15/s aging, 1e-12 white FM at 1 s, flicker
// at 5e-13, and an EFC with 1e-7 pull over a 20-bit DAC and a little curvature.
clocksim::oscillator_params ocxo_params() {
  clocksim::oscillator_params p;
  p.y0 = 3e-8;
  p.drift = 1e-15;
  p.noise = {0.0, 1e-24, 1e-30, 0.0};
  p.flicker_fm = 5e-13;
  p.warmup_amplitude = 2e-7;
  p.warmup_time = 300.0;
  p.efc1 = 1e-7;
  p.efc2 = 5e-9;
  p.code_min = 0;
  p.code_max = (1 << 20) - 1;
  return p;
}

// A navigation-class receiver (the first-target parts): 3 ns PPS noise after qErr, 8 ns
// quantization, 50 ns calibrated delay.
clocksim::receiver_params receiver_params(bool qerr) {
  clocksim::receiver_params r;
  r.clock_period = 8e-9;
  r.clock_y = 1.3e-7;
  r.noise = 3e-9;
  r.bias = 50e-9;
  r.qerr_noise = 0.5e-9;
  r.reports_qerr = qerr;
  return r;
}

discipline_config config(bool qerr) {
  discipline_config c;
  // The filter's model of the OCXO. Its flicker FM (5e-13) is not a finite-state process;
  // a random-walk term of 1e-27 covers it near the loop time constant (tested: with the
  // simulator's 1e-30 the CUSUM sees the model error as a step).
  c.ocxo = {0.0, 1e-24, 1e-27, 1e-36}; // q3: the aging rate itself wanders slowly
  const double q = 1.0 / static_cast<double>(capture_hz);
  // Measurement noise: receiver noise, qErr error (or the whole sawtooth), capture.
  c.measurement_variance = 9e-18 + (qerr ? 0.25e-18 : 64e-18 / 12) + q * q / 12;
  c.tc_lock = 1000.0;
  c.max_steer = 1e-7;
  // Biases that do not average once locked: half a capture count, and without qErr half
  // the receiver's 8 ns clock period (its sawtooth can hang).
  c.monitor.bias_allowance = q / 2 + (qerr ? 0.0 : 4e-9);
  return c;
}

// The whole device: oscillator, receiver, capture, disciplining, EFC actuation.
struct twin {
  clocksim::oscillator osc;
  clocksim::gnss_receiver rx;
  pps_phase<32> pps;
  discipline disc;
  servo::efc_model efc;
  servo::sigma_delta<2> sd;
  steering_ledger ledger;
  double code = (1 << 19);    // mid-scale
  double free_integral = 0.0; // the true EFC contribution, integrated (for the ledger test)
  std::int64_t k = 0;
  double extra_rx_error = 0.0; // test hooks: added to the next edge
  double spike_every = 0.0;
  bool qerr;
  // The output PPS schedule is anchored at the first captured edge (pps_phase measures
  // against it), so the truth is too: the oscillator's phase and the edge's own error
  // at that capture.
  bool anchored = false;
  double anchor = 0.0;
  double temperature = 25.0;             // the oscillator's, this second
  temperature_feedforward* ff = nullptr; // when set, its compensation is steered
  bool temperature_input = false;        // the discipline is told the temperature
  efc_dither* dither = nullptr;          // when set, the EFC gain is measured in the loop
  double reported_offset = 0.0;          // the dither offset the loop was last told of

  twin(std::uint64_t seed, bool with_qerr, const discipline_config& c,
       const clocksim::oscillator_params& p = ocxo_params())
      : osc(p, seed), rx(receiver_params(with_qerr), seed + 100),
        pps(pps_config{capture_hz, 50e-9, 1e-4}), disc(c),
        efc(0, (1 << 20) - 1, 0.8e-7), // the prior pull is 20% low
        sd(0, (1 << 20) - 1, 16), qerr(with_qerr) {}

  discipline_output step() {
    // An EFC dither started or stopped since the last second: its change is reported now.
    const double off = dither != nullptr ? dither->offset() : 0.0;
    if (off != reported_offset) {
      disc.perturbed(efc.frequency(code + off) - efc.frequency(code + reported_offset));
      reported_offset = off;
    }
    // The DAC code for this second (dithered), the oscillator runs one second on it.
    const auto request = static_cast<std::int64_t>(std::llround((code + off) * 65536.0));
    const double dac = static_cast<double>(sd.next(request));
    osc.step(1.0, temperature, dac);
    free_integral += osc.efc_frequency(dac);
    auto e = rx.pps(k);
    e.error += extra_rx_error;
    if (spike_every > 0 && k % static_cast<std::int64_t>(spike_every) == 0 && k > 0)
      e.error += 1e-6;
    phase_sample s;
    if (e.valid) {
      const auto raw = clocksim::capture_count(static_cast<double>(k) + e.error, osc.phase(),
                                               static_cast<double>(capture_hz), 32);
      s = pps.add(raw, k, qerr ? std::optional<double>(e.qerr) : std::nullopt);
      if (!anchored) {
        anchored = true;
        anchor = osc.phase() + e.error;
      }
    }
    const auto out = temperature_input ? disc.update(s, temperature) : disc.update(s);
    // Apply the requested change through the EFC model (its prior; a gain error only
    // changes the loop bandwidth, and the measurements correct the rest).
    // The feed-forward's change (if any) rides on the same actuator request; the loop is
    // told only of its own part, the compensation through compensated().
    const double comp = ff != nullptr ? ff->step(disc, temperature) : 0.0;
    const double gain = efc.gain_per_code(code);
    double new_code = code + (gain != 0 ? (out.request + comp) / gain : 0.0);
    new_code = new_code < 0 ? 0 : (new_code > (1 << 20) - 1 ? (1 << 20) - 1 : new_code);
    // The dither (if any) learns from the phase the loop used and moves its offset; its
    // change is reported as a perturbation, the loop's as applied (it learns into efc
    // before the realized changes are computed, so both use the same model).
    if (dither != nullptr)
      dither->step(out.used ? std::optional<double>(s.phase) : std::nullopt, code, efc);
    const double new_off = dither != nullptr ? dither->offset() : 0.0;
    const double realized = efc.frequency(new_code + off) - efc.frequency(code + off);
    if (dither != nullptr) // the model may have learned: the held offset's value now
      disc.relabel_perturbation(efc.frequency(new_code + off) - efc.frequency(new_code));
    disc.perturbed(efc.frequency(new_code + new_off) - efc.frequency(new_code + off));
    reported_offset = new_off;
    disc.applied(realized - comp);
    disc.compensated(comp);
    ledger.record(disc.steering(), 1.0); // the total steering held for the next second
    code = new_code;
    ++k;
    return out;
  }
  // The output PPS's true error against GNSS time (s).
  double true_error() const { return osc.phase() - anchor + disc.output_offset(); }
};

double rms(const std::vector<double>& v) {
  double s = 0;
  for (const double x : v)
    s += x * x;
  return std::sqrt(s / static_cast<double>(v.size()));
}

} // namespace

TEST_CASE("gpsdo: PPS captures become exact phase samples and bad numbering is refused") {
  pps_phase<32> p(pps_config{capture_hz, 0.0, 1e-4});
  // A clock 1e-6 fast: each GNSS second the counter advances 240 extra counts.
  std::uint64_t raw = 4'000'000'000u;
  auto s0 = p.add(raw, 100, std::nullopt);
  CHECK(s0.valid);
  CHECK(s0.phase == 0.0);
  raw += 240'000'240;
  auto s1 = p.add(raw & 0xffffffffu, 101, -2e-9); // across the 32-bit wrap
  CHECK(s1.valid);
  CHECK(std::fabs(s1.phase - (1e-6 - 2e-9)) < 1e-18);
  // The same edge labelled with the wrong second is a whole second off: refused.
  raw += 240'000'240;
  CHECK(!p.add(raw & 0xffffffffu, 103, std::nullopt).valid);
  CHECK(p.add(raw & 0xffffffffu, 102, std::nullopt).valid);
  // Two hours without edges (hundreds of counter wraps): resolved from the seconds.
  raw += 7200ull * 240'000'240;
  const auto late = p.add(raw & 0xffffffffu, 7302, std::nullopt);
  CHECK(late.valid);
  CHECK(std::fabs(late.phase - 7202e-6) < 1e-15);
  CHECK(std::fabs(p.quantization_variance() - 1.0 / (240e6 * 240e6 * 12)) < 1e-30);
}

// Review NM-3: the bound used to grow with the seconds since the first edge, so after
// about 1e4 s an edge a second off passed with phase -1 s.
TEST_CASE("gpsdo: a misnumbered PPS edge is refused late in the record") {
  pps_phase<32> p(pps_config{capture_hz, 0.0, 1e-4});
  std::uint64_t raw = 0;
  for (std::int64_t k = 0; k <= 100000; ++k, raw += 240'000'000)
    REQUIRE(p.add(raw & 0xffffffffu, k, std::nullopt).valid);
  // The edge of second 100001 labelled 100002, then 100000 (backwards), then correctly.
  CHECK(!p.add(raw & 0xffffffffu, 100002, std::nullopt).valid);
  CHECK(!p.add(raw & 0xffffffffu, 100000, std::nullopt).valid);
  const auto ok = p.add(raw & 0xffffffffu, 100001, std::nullopt);
  CHECK(ok.valid);
  CHECK(ok.phase == 0.0);
}

// Review M3T-4: a receiver that keeps labelling every edge a second late was refused only
// until the gap since the last accepted edge reached 1e4 s; then its edges passed, a whole
// second off. A streak of 12000 relabelled edges is refused to the end, and the first
// correctly labelled edge after it is accepted.
TEST_CASE("gpsdo: a PPS relabel streak longer than 1 / max_offset stays refused") {
  pps_phase<32> p(pps_config{capture_hz, 0.0, 1e-4});
  std::uint64_t raw = 0;
  std::int64_t k = 0;
  for (; k < 100; ++k, raw += 240'000'000)
    REQUIRE(p.add(raw & 0xffffffffu, k, std::nullopt).valid);
  int accepted = 0;
  for (int i = 0; i < 12000; ++i, ++k, raw += 240'000'000)
    accepted += p.add(raw & 0xffffffffu, k + 1, std::nullopt).valid ? 1 : 0;
  CHECK_EQ(accepted, 0);
  CHECK_EQ(p.refused(), 12000u);
  const auto ok = p.add(raw & 0xffffffffu, k, std::nullopt);
  CHECK(ok.valid);
  CHECK(ok.phase == 0.0);
}

// Review M3T-7: a clock 1e-5 fast drifts 2400 counts a second, 2.4e8 counts (a whole
// second) over 1e5 s; each edge is within reach of the last, so all are accepted.
TEST_CASE("gpsdo: a free-running clock 1e-5 off is accepted for 1e5 edges") {
  pps_phase<32> p(pps_config{capture_hz, 0.0, 1e-4});
  std::uint64_t raw = 0;
  int refused = 0;
  double last = 0;
  for (std::int64_t k = 0; k <= 100000; ++k, raw += 240'002'400) {
    const auto s = p.add(raw & 0xffffffffu, k, std::nullopt);
    refused += s.valid ? 0 : 1;
    last = s.phase;
  }
  CHECK_EQ(refused, 0);
  CHECK(std::fabs(last - 1.0) < 1e-12);
}

namespace {
// The seconds (update() calls times tau) at which a discipline fed perfect samples reaches
// acquire and lock, and then, with the samples gone, holdover.
struct mode_times {
  double acquire = -1, lock = -1, holdover = -1;
};
mode_times run_perfect(double tau) {
  discipline_config c;
  c.tau = tau;
  c.measurement_variance = 1e-18;
  discipline d(c);
  mode_times t;
  double now = 0;
  for (std::int64_t k = 1; now < 2000; ++k) {
    now = static_cast<double>(k) * tau;
    phase_sample s;
    s.valid = now < 1500; // the source goes away at 1500 s
    s.second = k;
    s.phase = 0.0;
    const auto out = d.update(s);
    if (t.acquire < 0 && out.m == mode::acquire)
      t.acquire = now;
    if (t.lock < 0 && out.m == mode::lock)
      t.lock = now;
    if (t.holdover < 0 && out.m == mode::holdover)
      t.holdover = now - 1500 + tau; // since the first update without a sample
  }
  return t;
}
} // namespace

TEST_CASE("gpsdo: the discipline's durations are seconds at any update interval") {
  // warmup_min, lock_dwell, holdover_after and the warm-up history counted update() calls,
  // as if tau were 1 s: at tau = 10 each lasted ten times its configured seconds.
  const auto one = run_perfect(1.0);
  const auto ten = run_perfect(10.0);
  std::printf("tau 1: acquire %g lock %g holdover %g; tau 10: acquire %g lock %g holdover %g\n",
              one.acquire, one.lock, one.holdover, ten.acquire, ten.lock, ten.holdover);
  // The history fills after 600 s of samples 60 s apart, from the first at 60 s.
  CHECK_EQ(one.acquire, 660.0);
  CHECK_EQ(ten.acquire, 660.0);
  // lock_dwell (300 s) inside the thresholds.
  CHECK_EQ(one.lock, 960.0);
  CHECK_EQ(ten.lock, 960.0);
  // holdover_after (5 s): five missed updates at 1 s, the first missed one at 10 s.
  CHECK_EQ(one.holdover, 5.0);
  CHECK_EQ(ten.holdover, 10.0);
}

TEST_CASE("gpsdo: a duration that tau divides is not lengthened by the division's rounding") {
  // 21 / 0.35 is 60.00000000000001 in double: ceil would make it 61 updates.
  discipline_config c;
  c.tau = 0.35;
  c.measurement_variance = 1e-18;
  c.warmup_max = 1; // acquire after a second's updates (three)
  c.holdover_after = 21;
  discipline d(c);
  phase_sample s;
  s.valid = true;
  for (int k = 0; k < 3; ++k) {
    ++s.second;
    (void)d.update(s);
  }
  REQUIRE(d.current_mode() == mode::acquire);
  s.valid = false;
  int missed = 0;
  while (d.current_mode() != mode::holdover && missed < 100) {
    ++s.second;
    (void)d.update(s);
    ++missed;
  }
  CHECK_EQ(missed, 60);
}

TEST_CASE("gpsdo: max_slew is per second: one update of tau seconds slews max_slew * tau") {
  for (const double tau : {1.0, 10.0}) {
    discipline_config c;
    c.tau = tau;
    c.measurement_variance = 1e-18;
    c.warmup_max = 1; // acquire from the first update
    discipline d(c);
    phase_sample s;
    s.valid = true;
    s.second = 1;
    s.phase = 5e-7; // under step_threshold; -phase / tc_acquire is far past the slew limit
    const auto out = d.update(s);
    REQUIRE(out.m == mode::acquire);
    CHECK(std::fabs(std::fabs(out.request) - c.max_slew * tau) < 1e-15);
  }
}

TEST_CASE("gpsdo: the loop time constant is the GNSS / OCXO stability crossover") {
  // 3 ns white PM (AVAR 3r / tau^2) against 1e-12 white FM (q1 / tau): equal at
  // tau = 3 r / q1 = 2.7e7 s, beyond the search range, which then returns its end.
  const estimation::clock_noise gnss{9e-18, 0, 0, 0};
  const estimation::clock_noise osc{0, 1e-24, 0, 0};
  CHECK(crossover_time(gnss, osc) == 1e6);
  // A noisier oscillator (q1 = 1e-20, 1e-10 at 1 s) crosses at 3 r / q1 = 2700 s.
  const double t1 = crossover_time(gnss, estimation::clock_noise{0, 1e-20, 0, 0});
  CHECK(std::fabs(t1 / 2700.0 - 1) < 1e-9);
  const estimation::clock_noise osc2{0, 1e-24, 1e-30, 0}; // with random walk FM
  const double t2 = crossover_time(gnss, osc2);
  CHECK(t2 > 1e3);
  CHECK(t2 < 1e5);
  CHECK(std::fabs(estimation::model_avar(gnss, 0, t2) / estimation::model_avar(osc2, 0, t2) - 1) <
        1e-9);
}

TEST_CASE("gpsdo: from a cold start the twin warms, acquires, locks and holds a few ns") {
  twin d(1, true, config(true));
  std::int64_t locked_at = -1;
  std::vector<double> err;
  for (int s = 0; s < 6 * 3600; ++s) {
    const auto out = d.step();
    if (out.m == mode::lock && locked_at < 0)
      locked_at = s;
    if (s >= 4 * 3600)
      err.push_back(d.true_error());
  }
  REQUIRE(locked_at > 0);
  CHECK(locked_at < 3600); // warm-up (~20 min here) plus acquisition and dwell
  CHECK(d.disc.current_mode() == mode::lock);
  CHECK(rms(err) < 5e-9);
  CHECK(std::fabs(d.disc.filter().state()[1]) < 1e-11); // frequency error
  // ... with the EFC gain 20% wrong (the model's prior; learning it from code steps is
  // servo_test's).
}

TEST_CASE("gpsdo: without qErr the sawtooth is averaged and the error stays bounded") {
  twin d(2, false, config(false));
  std::vector<double> err;
  for (int s = 0; s < 6 * 3600; ++s) {
    d.step();
    if (s >= 4 * 3600)
      err.push_back(d.true_error());
  }
  CHECK(d.disc.current_mode() == mode::lock);
  CHECK(rms(err) < 10e-9);
}

TEST_CASE("gpsdo: holdover stays within its predicted bound and recovers without a step") {
  twin d(3, true, config(true));
  for (int s = 0; s < 4 * 3600; ++s)
    d.step();
  REQUIRE(d.disc.current_mode() == mode::lock);
  const double start_err = d.true_error();
  const double bound = 3 * d.disc.holdover_sigma(7200.0);
  REQUIRE(d.rx.add_outage(d.k, d.k + 7200)); // two hours without GNSS
  bool entered = false;
  for (int s = 0; s < 7200; ++s)
    entered = (d.step().m == mode::holdover) || entered;
  CHECK(entered);
  const double drift_err = d.true_error() - start_err;
  CHECK(std::fabs(drift_err) < bound);
  CHECK(std::fabs(drift_err) < 1e-6); // the profile's holdover class
  // Recovery: GNSS is back; the phase is slewed out at a bounded frequency, never stepped.
  double max_freq = 0;
  bool stepped = false;
  for (int s = 0; s < 4 * 3600; ++s) {
    const auto out = d.step();
    stepped = stepped || out.phase_step != 0.0;
    if (out.m == mode::recovery)
      max_freq = std::fmax(max_freq, std::fabs(out.frequency));
  }
  CHECK(!stepped);
  CHECK(max_freq < 5e-9 + 1e-9);
  CHECK(d.disc.current_mode() == mode::lock);
  CHECK(std::fabs(d.true_error()) < 20e-9);
}

// A phase that is not a number (a driver's division by nothing) counts as no pulse, from the
// first second on: with it the loop does to the bit what it does with an absent one.
TEST_CASE("gpsdo: a phase that is not finite counts as no pulse and is counted") {
  const double bad[] = {std::nan(""), HUGE_VAL, -HUGE_VAL};
  discipline told(config(true)), absent(config(true));
  clocksim::normal_source noise(5);
  std::uint32_t given = 0;
  bool same = true, finite = true;
  for (std::int64_t k = 0; k < 4 * 3600; ++k) {
    // Now and then before the lock, a run of six in it, and a run at the start.
    const bool broken = k < 7 || k % 601 == 5 || (k >= 10000 && k < 10006);
    const phase_sample s{true, k, 3e-9 * noise.normal()};
    const auto a = told.update(broken ? phase_sample{true, k, bad[k % 3]} : s);
    const auto b = absent.update(broken ? phase_sample{false, k, 0.0} : s);
    told.applied(a.request);
    absent.applied(b.request);
    given += broken ? 1 : 0;
    same = same && a.m == b.m && a.request == b.request && a.phase == b.phase &&
           a.sigma_phase == b.sigma_phase && a.used == b.used;
    finite = finite && std::isfinite(a.request) && std::isfinite(a.phase);
  }
  CHECK(same);
  CHECK(finite);
  CHECK(told.current_mode() == mode::lock);
  CHECK_EQ(told.not_finite(), given);
  CHECK_EQ(absent.not_finite(), 0u);
}

TEST_CASE("gpsdo: a qErr that is not finite refuses its pulse and no other") {
  pps_phase<32> pps(pps_config{capture_hz, 0.0, 1e-4});
  CHECK_EQ(pps.add(1000, 0, 1e-9).phase, 1e-9);
  CHECK(!pps.add(1000 + capture_hz, 1, std::nan("")).valid);
  CHECK(!pps.add(1000 + 2 * capture_hz, 2, HUGE_VAL).valid);
  CHECK_EQ(pps.refused(), 2u);
  const auto next = pps.add(static_cast<std::uint32_t>(1000 + 3 * capture_hz), 3, 2e-9);
  CHECK(next.valid);
  CHECK_EQ(next.phase, 2e-9);
}

TEST_CASE("gpsdo: isolated outliers are rejected and do not disturb the output") {
  twin clean(4, true, config(true)), spiky(4, true, config(true));
  spiky.spike_every = 500.0; // a 1 us glitch every 500 s
  std::vector<double> e1, e2;
  int rejected = 0;
  for (int s = 0; s < 6 * 3600; ++s) {
    clean.step();
    const auto out = spiky.step();
    rejected += out.last_fault == fault::outlier;
    if (s >= 4 * 3600) {
      e1.push_back(clean.true_error());
      e2.push_back(spiky.true_error());
    }
  }
  CHECK(rejected >= 6 * 3600 / 500 - 3);
  CHECK(std::fabs(rms(e2) - rms(e1)) < 0.5e-9);
}

// Quarantines a monitor with a run of large positive residuals, then feeds it a steady
// one: the number of steady samples it takes to offer the source back.
static int samples_to_reacquire(int recover) {
  monitor_config c;
  c.recover = recover;
  source_monitor m(c);
  while (m.state() != source_state::quarantined)
    (void)m.assess({1.0, 1e-4});
  for (int n = 1; n <= 2 * max_recover; ++n)
    if (m.assess({0.5, 1e-4}).reacquire)
      return n;
  return -1;
}

TEST_CASE("gpsdo: monitor_config::recover is taken from min_recover to max_recover, every "
          "sample of it used, and refused outside") {
  monitor_config c;
  for (const int r : {min_recover, max_recover}) {
    c.recover = r;
    CHECK(source_monitor::valid(c));
    CHECK_EQ(samples_to_reacquire(r), r);
  }
  c.recover = min_recover - 1;
  CHECK(!source_monitor::valid(c));
  c.recover = max_recover + 1;
  CHECK(!source_monitor::valid(c));
  // Constructed anyway, it panics (in a child process).
  const ::pid_t pid = ::fork();
  if (pid == 0) {
    source_monitor m(c);
    vtr::testing::exit_child(0);
  }
  int status = 0;
  ::waitpid(pid, &status, 0);
  CHECK(!(WIFEXITED(status) && WEXITSTATUS(status) == 0));
}

// How often a monitor calls a good source faulty in so many days of samples, one a second.
// The errors have variance 1, and `wander` (a standard deviation) more that lasts for some
// 100 samples; the monitor is told the sum.
static int faults_of_a_good_source(int days, double wander, double allowance, std::uint64_t seed) {
  monitor_config c;
  c.bias_allowance = allowance;
  source_monitor m(c);
  clocksim::normal_source random(seed);
  const double keep = std::exp(-1.0 / 100), fresh = wander * std::sqrt(1 - keep * keep);
  double slow = 0;
  int faults = 0;
  for (std::int64_t k = 0; k < days * std::int64_t{86400}; ++k) {
    slow = keep * slow + fresh * random.normal();
    if (m.assess({slow + random.normal(), 1 + wander * wander}).kind == fault::step) {
      ++faults;
      m.accept();
    }
  }
  return faults;
}

TEST_CASE("gpsdo: a good source with independent errors is called faulty at most once in "
          "100 days") {
  int faults = 0;
  for (const std::uint64_t seed : {71, 72, 73, 74})
    faults += faults_of_a_good_source(50, 0, 0, seed);
  CHECK(faults <= 5); // 2 are expected in 200 days; with a threshold of 12, some 30
}

TEST_CASE("gpsdo: an error that wanders is no fault once the monitor allows three times it") {
  CHECK(faults_of_a_good_source(10, 0.5, 0, 81) > 50);
  CHECK_EQ(faults_of_a_good_source(10, 0.5, 1.5, 81), 0);
}

TEST_CASE("gpsdo: a lasting shift of one standard deviation is found within 40 samples on "
          "average") {
  clocksim::normal_source random(91);
  constexpr int tries = 1000;
  std::int64_t samples = 0;
  for (int i = 0; i < tries; ++i) {
    source_monitor m;
    for (int n = 0; n < 1000 && m.state() == source_state::healthy; ++n, ++samples)
      (void)m.assess({1 + random.normal(), 1});
  }
  const double mean = static_cast<double>(samples) / tries;
  CHECK(mean > 20);
  CHECK(mean < 40);
}

TEST_CASE("gpsdo: a GNSS step is quarantined, then accepted deliberately") {
  twin d(5, true, config(true));
  for (int s = 0; s < 4 * 3600; ++s)
    d.step();
  REQUIRE(d.disc.current_mode() == mode::lock);
  d.extra_rx_error = 300e-9; // the receiver's time moves 300 ns (an antenna change)
  bool saw_step = false;
  double max_freq = 0;
  for (int s = 0; s < 3 * 3600; ++s) {
    const auto out = d.step();
    saw_step = saw_step || out.last_fault == fault::step;
    max_freq = std::fmax(max_freq, std::fabs(out.frequency));
    CHECK(out.phase_step == 0.0);
  }
  CHECK(saw_step);
  // Accepted: the output follows the new GNSS time (the receiver now reports 300 ns
  // late, so the output is 300 ns behind the old truth) without a frequency jump.
  CHECK(std::fabs(d.true_error() + 300e-9) < 20e-9);
  CHECK(max_freq < 2e-9);
}

TEST_CASE("gpsdo: the ensemble attributes a fault to GNSS, the OCXO or the TCXO") {
  auto run = [](int which) {
    clocksim::oscillator_params po = ocxo_params();
    po.warmup_amplitude = 0;
    clocksim::oscillator_params pt;
    pt.y0 = 2e-7;
    pt.noise = {0.0, 1e-20, 1e-26, 0.0};
    clocksim::oscillator ocxo(po, 10), tcxo(pt, 11);
    clocksim::gnss_receiver rx(receiver_params(true), 12);
    ensemble_config c;
    c.ocxo = {0, 1e-24, 1e-30, 1e-44};
    c.tcxo = {0, 1e-20, 1e-26, 1e-40};
    c.gnss_variance = 9e-18 + 0.25e-18;
    c.capture_variance = 2 * (1.0 / (240e6 * 240e6 * 12));
    ensemble ens(c);
    pps_phase<32> pg(pps_config{capture_hz, 50e-9, 1e-4});
    suspect first = suspect::none;
    for (std::int64_t k = 0; k < 4000; ++k) {
      ocxo.step(1.0, 25.0, (1 << 19));
      tcxo.step(1.0);
      auto e = rx.pps(k);
      double ocxo_jump = 0, tcxo_jump = 0;
      if (k >= 3000) {
        if (which == 0)
          e.error += 200e-9; // GNSS moves
        if (which == 1)
          ocxo_jump = 200e-9; // the OCXO's phase jumps
        if (which == 2)
          tcxo_jump = 200e-9; // the TCXO's phase jumps
      }
      const double xo = ocxo.phase() + ocxo_jump, xt = tcxo.phase() + tcxo_jump;
      const auto raw = clocksim::capture_count(static_cast<double>(k) + e.error, xo, 240e6, 32);
      const phase_sample zg = pg.add(raw, k, e.qerr);
      // The OCXO's PPS on the TCXO counter: TCXO minus OCXO phase, quantized by the
      // capture at 240 MHz.
      const double cross = std::floor((xt - xo) * 240e6) / 240e6;
      const phase_sample zc{true, k, cross};
      const auto out = ens.update(zg, zc);
      if (k >= 3000 && out.fault != suspect::none && first == suspect::none)
        first = out.fault;
    }
    return first;
  };
  CHECK(run(0) == suspect::gnss);
  CHECK(run(1) == suspect::ocxo);
  CHECK(run(2) == suspect::tcxo);
}

// Review NM-12: a GNSS step is reacquired as a re-alignment of both clocks' states (each
// is measured against GNSS), with the rate and a re-opened covariance as discipline does;
// shifting the OCXO's phase alone made the next cross measurement look like a TCXO step.
TEST_CASE("gpsdo: the ensemble takes a phase that is not finite for an absent one") {
  ensemble_config c;
  c.ocxo = {0.0, 1e-24, 1e-30, 0.0};
  c.tcxo = {0.0, 1e-20, 1e-26, 0.0};
  c.gnss_variance = 9e-18;
  c.capture_variance = 1e-22;
  ensemble told(c), absent(c);
  const phase_sample none{};
  for (std::int64_t k = 0; k < 40; ++k) {
    const phase_sample good{true, k, 1e-9}, bad{true, k, std::nan("")};
    told.update(k % 4 == 1 ? bad : good, k % 4 == 2 ? bad : good);
    absent.update(k % 4 == 1 ? none : good, k % 4 == 2 ? none : good);
  }
  for (std::size_t i = 0; i < 6; ++i)
    CHECK_EQ(told.filter().state()[i], absent.filter().state()[i]);
}

TEST_CASE("gpsdo: the ensemble reacquires a GNSS step without blaming the TCXO") {
  clocksim::oscillator_params po = ocxo_params();
  po.warmup_amplitude = 0;
  clocksim::oscillator_params pt;
  pt.y0 = 2e-7;
  pt.noise = {0.0, 1e-20, 1e-26, 0.0};
  clocksim::oscillator ocxo(po, 10), tcxo(pt, 11);
  clocksim::gnss_receiver rx(receiver_params(true), 12);
  ensemble_config c;
  c.ocxo = {0, 1e-24, 1e-30, 1e-44};
  c.tcxo = {0, 1e-20, 1e-26, 1e-40};
  c.gnss_variance = 9e-18 + 0.25e-18;
  c.capture_variance = 2 * (1.0 / (240e6 * 240e6 * 12));
  ensemble ens(c);
  pps_phase<32> pg(pps_config{capture_hz, 50e-9, 1e-4});
  int tcxo_blamed = 0, gnss_used_late = 0, cross_used_late = 0;
  for (std::int64_t k = 0; k < 8000; ++k) {
    ocxo.step(1.0, 25.0, (1 << 19));
    tcxo.step(1.0);
    auto e = rx.pps(k);
    if (k >= 3000)
      e.error += 200e-9; // GNSS moves for good
    const double xo = ocxo.phase(), xt = tcxo.phase();
    const auto raw = clocksim::capture_count(static_cast<double>(k) + e.error, xo, 240e6, 32);
    const phase_sample zg = pg.add(raw, k, e.qerr);
    const phase_sample zc{true, k, std::floor((xt - xo) * 240e6) / 240e6};
    const auto out = ens.update(zg, zc);
    tcxo_blamed += k >= 3000 && out.fault == suspect::tcxo ? 1 : 0;
    gnss_used_late += k >= 7000 && out.used_gnss ? 1 : 0;
    cross_used_late += k >= 7000 && out.used_cross ? 1 : 0;
  }
  std::printf("GNSS step: TCXO blamed %d times; last 1000 s used GNSS %d, cross %d\n", tcxo_blamed,
              gnss_used_late, cross_used_late);
  CHECK(tcxo_blamed == 0);
  CHECK(gnss_used_late > 990);
  CHECK(cross_used_late > 990);
}

// Review M3T-6: the case above passes with the offset shift alone. Here GNSS steps by
// 200 ns and from then on runs 2e-10 fast against the clocks, then steps again 400 s
// later: the reacquire carries the rate into both frequency states (without it, the
// filter learns the rate slowly and its GNSS innovations fault again), and re-opens the
// covariance so the second step is reacquired as quickly as the first.
TEST_CASE("gpsdo: the ensemble reacquires a GNSS step with a rate change, and a second step") {
  clocksim::oscillator_params po = ocxo_params();
  po.warmup_amplitude = 0;
  clocksim::oscillator_params pt;
  pt.y0 = 2e-7;
  pt.noise = {0.0, 1e-20, 1e-26, 0.0};
  clocksim::oscillator ocxo(po, 10), tcxo(pt, 11);
  clocksim::gnss_receiver rx(receiver_params(true), 12);
  ensemble_config c;
  c.ocxo = {0, 1e-24, 1e-30, 1e-44};
  c.tcxo = {0, 1e-20, 1e-26, 1e-40};
  c.gnss_variance = 9e-18 + 0.25e-18;
  c.capture_variance = 2 * (1.0 / (240e6 * 240e6 * 12));
  ensemble ens(c);
  pps_phase<32> pg(pps_config{capture_hz, 50e-9, 1e-4});
  constexpr double rate = 2e-10;
  int tcxo_blamed = 0, faults[2] = {}, used_after[2] = {};
  double y_before = 0, y_after = 0, x0_last = 0;
  for (std::int64_t k = 0; k < 6000; ++k) {
    ocxo.step(1.0, 25.0, (1 << 19));
    tcxo.step(1.0);
    auto e = rx.pps(k);
    if (k >= 3000)
      e.error += 200e-9 + rate * static_cast<double>(k - 3000);
    if (k >= 3400)
      e.error += 300e-9;
    const double xo = ocxo.phase(), xt = tcxo.phase();
    const auto raw = clocksim::capture_count(static_cast<double>(k) + e.error, xo, 240e6, 32);
    const phase_sample zg = pg.add(raw, k, e.qerr);
    const phase_sample zc{true, k, std::floor((xt - xo) * 240e6) / 240e6};
    const auto out = ens.update(zg, zc);
    // The frequency at the reacquire itself (the phase state jumps by the step), before
    // the filter could learn the rate from the measurements that follow.
    const double x0 = ens.filter().state()[0];
    if (k == 2999)
      y_before = ens.filter().state()[1];
    if (k >= 3000 && y_after == 0 && std::fabs(x0 - x0_last) > 100e-9)
      y_after = ens.filter().state()[1];
    x0_last = x0;
    tcxo_blamed += k >= 3000 && out.fault == suspect::tcxo ? 1 : 0;
    // Faults and use in the 300 s that follow each step's quarantine (about 70 s).
    for (int s = 0; s < 2; ++s) {
      const std::int64_t from = (s == 0 ? 3000 : 3400) + 100, to = from + 300;
      if (k >= from && k < to) {
        faults[s] += out.fault != suspect::none ? 1 : 0;
        used_after[s] += out.used_gnss ? 1 : 0;
      }
    }
  }
  std::printf("rate step: frequency moved %.3g (GNSS rate %g); faults %d, %d; GNSS used %d, %d of "
              "300\n",
              y_after - y_before, rate, faults[0], faults[1], used_after[0], used_after[1]);
  CHECK(tcxo_blamed == 0);
  // The quarantine's 60-sample line estimates the rate to some 3e-11 (measured 1.35e-10
  // with this seed); without the rate the move is near 0.
  CHECK(std::fabs(std::fabs(y_after - y_before) - rate) < 0.5 * rate);
  // At most an isolated outlier (this seed has one, 77 s after the reacquire).
  CHECK(faults[0] <= 1);
  CHECK(faults[1] <= 1);
  CHECK(used_after[0] >= 295);
  CHECK(used_after[1] >= 295);
}

namespace {
// An OCXO with a temperature coefficient (5e-10/K and 2e-11/K^2) in a room that swings
// +-2 K over six hours: +-1e-9 of frequency, which the filter's drift state follows in
// lock but cannot predict through a two-hour holdover.
clocksim::oscillator_params warm_room_ocxo() {
  auto p = ocxo_params();
  p.temp_coeff = 5e-10;
  p.temp_coeff2 = 2e-11;
  return p;
}
double room(std::int64_t s) {
  return 25.0 + 2.0 * std::sin(2.0 * 3.14159265358979323846 * static_cast<double>(s) / 21600.0);
}
// Locks for 14 hours in the room (learning, if ff is set), then 2 hours of holdover;
// returns the phase drift over the holdover. The loop is told the temperature, with a
// tempco bound of twice the oscillator's (review NM-17: without it, the swing throws the
// loop out of lock every half hour, and each re-entry restarts the feed-forward's
// learning, which needs 40 minutes of lock before its first difference).
template <class Room>
double holdover_in(temperature_feedforward* ff, const clocksim::oscillator_params& p,
                   Room room_at) {
  auto c = config(true);
  c.tempco_bound = 1.2e-9;
  twin d(7, true, c, p);
  d.temperature_input = true;
  d.ff = ff;
  for (int s = 0; s < 14 * 3600 + 5400; ++s) { // with room(), ends at a temperature peak
    d.temperature = room_at(d.k);
    d.step();
  }
  REQUIRE(d.disc.current_mode() == mode::lock);
  const double start = d.true_error();
  REQUIRE(d.rx.add_outage(d.k, d.k + 7200));
  for (int s = 0; s < 7200; ++s) {
    d.temperature = room_at(d.k);
    d.step();
  }
  return d.true_error() - start;
}
// In the swinging room, the holdover starting where the temperature curves the most.
double holdover_in_warm_room(temperature_feedforward* ff) {
  return holdover_in(ff, warm_room_ocxo(), room);
}
} // namespace

namespace {
struct swing_run {
  int lock_exits = 0;   // transitions out of lock
  int step_faults = 0;  // steps the monitor called while the room swung
  double rms_error = 0; // true output error after the first lock, s
  bool step_seen = false;
  bool step_quarantined = false;
};
// The +-2 K room with no feed-forward (review NM-17): two days after the first lock,
// then (optionally) a 300 ns GNSS step.
swing_run run_swinging_room(double tempco_bound, bool with_step, std::int64_t seconds) {
  auto c = config(true);
  c.tempco_bound = tempco_bound;
  twin d(7, true, c, warm_room_ocxo());
  d.temperature_input = true;
  swing_run r;
  std::vector<double> err;
  bool was_locked = false, locked_once = false;
  for (std::int64_t s = 0; s < seconds; ++s) {
    d.temperature = room(d.k);
    const auto out = d.step();
    if (was_locked && out.m != mode::lock)
      ++r.lock_exits;
    if (locked_once && out.last_fault == fault::step)
      ++r.step_faults;
    was_locked = out.m == mode::lock;
    locked_once = locked_once || was_locked;
    if (locked_once)
      err.push_back(d.true_error());
  }
  REQUIRE(locked_once);
  r.rms_error = rms(err);
  if (with_step) {
    d.extra_rx_error = 300e-9;
    for (int s = 0; s < 600; ++s) {
      d.temperature = room(d.k);
      const auto out = d.step();
      r.step_seen = r.step_seen || out.last_fault == fault::step;
      r.step_quarantined = r.step_quarantined || out.m != mode::lock;
    }
  }
  return r;
}
} // namespace

// Review NM-17: in a room swinging +-2 K over six hours, an OCXO of 5e-10/K changes its
// frequency by up to 2.9e-13/s and its drift by up to 8.5e-17/s^2, far past the filter's
// random-run noise (1e-36/s^3). The monitor read the model error as steps, quarantined
// the source and left lock about every 2000 s. With the temperature and a tempco bound,
// the wander is in the filter's model: no exits in 12 hours (two swings), and a real step
// is still caught. The bound needs a margin over the true slope (5.8e-10/K at the
// swing's ends): the smoothed rate lags by a minute, it is zero where the temperature
// turns and the drift changes most, and the EFC prior is 20% low, so the loop's own
// steering moves the frequency 25% more than the filter is told.
// Measured over a day (seed 7): 6e-10/K, 8 exits; 1.2e-9/K, none, 18.5 ns rms; 2.4e-9/K,
// 13.1 ns; 5e-9/K, 9.3 ns.
TEST_CASE("gpsdo: a swinging room with a tempco bound keeps lock and still catches a step") {
  const auto r = run_swinging_room(1.2e-9, true, 12 * 3600 + 3600);
  std::printf("+-2 K room, tempco bound 1.2e-9/K: %d lock exits, %d step faults, %.3g s rms; "
              "a 300 ns step seen %d\n",
              r.lock_exits, r.step_faults, r.rms_error, r.step_seen ? 1 : 0);
  CHECK_EQ(r.lock_exits, 0);
  CHECK_EQ(r.step_faults, 0);
  CHECK(r.rms_error < 20e-9);
  CHECK(r.step_seen);
  CHECK(r.step_quarantined);
}

// A sensor that reads NaN, or a constant room, adds nothing to the model; a glitch of
// 100 K is clamped to max_temperature_rate.
TEST_CASE("gpsdo: the tempco bound ignores a non-finite temperature and clamps a glitch") {
  auto c = config(true);
  c.tempco_bound = 1e-9;
  discipline plain(config(true)), nan_fed(c), constant(c), glitch(c), capped(c);
  phase_sample s;
  s.valid = true;
  for (int k = 0; k < 600; ++k) {
    s.phase = 1e-9 * k;
    const double a = plain.update(s).sigma_phase;
    CHECK_EQ(nan_fed.update(s, std::nan("")).sigma_phase, a);
    CHECK_EQ(constant.update(s, 25.0).sigma_phase, a);
    // The glitches' rates are clamped to 0.01 K/s, so one of 100 K and one of 1000 K open
    // the filter the same, and only so far, while both smoothed rates stay past the clamp
    // (a minute for the smaller).
    const double g = glitch.update(s, k == 300 ? 125.0 : 25.0).sigma_phase;
    const double r = capped.update(s, k == 300 ? 1025.0 : 25.0).sigma_phase;
    if (k <= 330)
      CHECK_EQ(g, r);
    if (k == 301)
      CHECK(g > a);
  }
}

// The same room without the bound (the model as before): the hazard NM-17 named, kept as
// a test so the bound's effect stays measured.
TEST_CASE("gpsdo: a swinging room without a tempco bound leaves lock") {
  const auto r = run_swinging_room(0.0, false, 6 * 3600 + 3600);
  std::printf("+-2 K room, no tempco bound: %d lock exits, %d step faults\n", r.lock_exits,
              r.step_faults);
  CHECK(r.lock_exits > 3);
}

// Review M3T-1: once the temperature had moved, the feed-forward kept learning at a
// constant temperature, where the features are constant, and the oscillator's aging
// walked the temperature coefficients away (to 11 times their cap after 6 days; a
// holdover then ran -82.5 us off against 4.3 ns plain). The OCXO has no tempco: any
// compensation is error.
TEST_CASE("gpsdo: temperature feed-forward learns nothing at a constant temperature after a "
          "swing") {
  // Aging of 3e-15/s (real OCXOs: 1e-15 to 1e-14) walked them past their cap within a day.
  constexpr std::int64_t excite_end = 12 * 3600, lock_end = excite_end + 86400;
  auto aging = ocxo_params();
  aging.drift = 3e-15;
  const auto room_at = [](std::int64_t s) {
    if (s < excite_end)
      return 30.0 + 2.0 * std::sin(2.0 * 3.14159265358979323846 * static_cast<double>(s) / 21600.0);
    if (s < lock_end)
      return 30.0;
    return 30.0 - 5.0 * static_cast<double>(s - lock_end) / 7200.0;
  };
  double error[2] = {};
  temperature_feedforward ff;
  linalg::vector<3> frozen{};
  for (int with_ff = 0; with_ff < 2; ++with_ff) {
    twin d(7, true, config(true), aging);
    d.ff = with_ff ? &ff : nullptr;
    while (d.k < lock_end) {
      d.temperature = room_at(d.k);
      d.step();
      // The spread over the memory (1e4 s) falls below min_spread about 6 hours into the
      // constant room; from then on nothing is learned.
      if (d.k == excite_end + 12 * 3600)
        frozen = ff.coefficients();
    }
    REQUIRE(d.disc.current_mode() == mode::lock);
    const double start = d.true_error();
    REQUIRE(d.rx.add_outage(d.k, d.k + 7200));
    for (int s = 0; s < 7200; ++s) {
      d.temperature = room_at(d.k);
      d.step();
    }
    error[with_ff] = d.true_error() - start;
  }
  std::printf("swing, then a day at 30 C, no tempco: %.3g s plain, %.3g s with feed-forward; "
              "learned %.3g/K %.3g/K^2\n",
              error[0], error[1], ff.coefficients()[1], ff.coefficients()[2]);
  CHECK(ff.active());                       // it learned during the swing
  CHECK(ff.coefficients()[1] == frozen[1]); // and nothing in the constant room
  CHECK(ff.coefficients()[2] == frozen[2]);
  // Measured (seed 7): 1.12 ns plain, -1.95 ns with feed-forward, -9.5e-15/K learned. With
  // no aging term the swing itself taught 1.85e-10/K of aging as tempco and the holdover
  // ran 1.28 us off (M3T-1's remainder); the differenced regression's constant takes the
  // aging. Before the spread gate the coefficients also kept walking in the constant
  // room, and the holdover ran tens of microseconds off.
  CHECK(std::fabs(ff.coefficients()[1]) < 2e-11);
  CHECK(std::fabs(error[1] - error[0]) < 50e-9);
}

// Review NM-1: at a constant temperature (1, dT, dT^2) are collinear, and the regression
// used to put the oscillator's offset on the temperature terms, steering a later holdover
// off by hundreds of microseconds.
TEST_CASE("gpsdo: temperature feed-forward learns nothing from a constant temperature") {
  constexpr std::int64_t lock_end = 14 * 3600 + 5400;
  const auto ramp = [](std::int64_t s) { // 30 C in lock, then down to 25 C in holdover
    return s < lock_end ? 30.0 : 30.0 - 5.0 * static_cast<double>(s - lock_end) / 7200.0;
  };
  const double plain = holdover_in(nullptr, ocxo_params(), ramp);
  temperature_feedforward ff;
  const double compensated = holdover_in(&ff, ocxo_params(), ramp);
  std::printf("constant 30 C, no tempco: %.3g s plain, %.3g s with feed-forward; "
              "learned %.3g/K %.3g/K^2, active %d\n",
              plain, compensated, ff.coefficients()[1], ff.coefficients()[2], ff.active() ? 1 : 0);
  // The temperature never moved while it learned: the coefficients are unconstrained
  // (they wander within their prior), so they must not steer.
  CHECK(!ff.active());
  CHECK(ff.compensation() == 0.0);
  // Measured: 1.43 ns either way (seed 7); before the fix, hundreds of microseconds.
  CHECK(std::fabs(compensated - plain) < 1e-8);
}

// A room that moves just past the spread threshold, an OCXO with no tempco, far from
// t_ref: the learned tempco stays near 0 and, since only the change from the learning
// mean is compensated, the coefficients' noise does not become a frequency level (which
// used to throw the loop out of lock).
TEST_CASE("gpsdo: temperature feed-forward with no tempco learns a near-zero coefficient") {
  const auto small_room = [](std::int64_t s) {
    return 30.0 + std::sin(2.0 * 3.14159265358979323846 * static_cast<double>(s) / 21600.0);
  };
  const double plain = holdover_in(nullptr, ocxo_params(), small_room);
  temperature_feedforward ff;
  const double compensated = holdover_in(&ff, ocxo_params(), small_room);
  std::printf("+-1 K room at 30 C, no tempco: %.3g s plain, %.3g s with feed-forward; "
              "learned %.3g/K %.3g/K^2\n",
              plain, compensated, ff.coefficients()[1], ff.coefficients()[2]);
  REQUIRE(ff.active());
  // Measured: 2.1e-13/K learned, 49 ns against 45 ns plain (seed 7; the tempco bound
  // costs the plain loop's drift estimate in a moving room, 1.4 ns without it).
  CHECK(std::fabs(ff.coefficients()[1]) < 2e-10);
  CHECK(std::fabs(compensated) < std::fabs(plain) + 1e-7);
}

// Review M3T-1's remainder: an OCXO that both ages (3e-15/s) and has a tempco, in the
// swinging room. Without an aging term the regression put part of the aging on the
// temperature terms; the differenced regression's constant takes it.
TEST_CASE("gpsdo: temperature feed-forward separates aging from tempco during a swing") {
  auto p = warm_room_ocxo();
  p.drift = 3e-15;
  temperature_feedforward ff;
  const double compensated = holdover_in(&ff, p, room);
  const auto k = ff.coefficients();
  std::printf("+-2 K room, aging 3e-15/s: %.3g s with feed-forward; learned aging %.3g/s, "
              "%.3g/K, %.3g/K^2\n",
              compensated, k[0], k[1], k[2]);
  REQUIRE(ff.active());
  // In the steering model's units (the EFC prior 20% low): 0.8 of the truth. Measured
  // (seed 7): 2.47e-15/s and 4.13e-10/K; 42 ns compensated (2.41 us plain, measured once
  // and not repeated here to keep the test's run time).
  CHECK(std::fabs(k[1] - 0.8 * 5e-10) < 0.1 * 0.8 * 5e-10);
  CHECK(std::fabs(k[0] - 0.8 * 3e-15) < 0.2 * 0.8 * 3e-15);
  CHECK(std::fabs(compensated) < 100e-9);
}

TEST_CASE("gpsdo: temperature feed-forward learned in lock cuts the holdover error") {
  const double plain = holdover_in_warm_room(nullptr);
  temperature_feedforward ff;
  const double compensated = holdover_in_warm_room(&ff);
  std::printf("holdover in a +-2 K room: %.3g s plain, %.3g s with feed-forward; "
              "learned %.3g/K %.3g/K^2\n",
              plain, compensated, ff.coefficients()[1], ff.coefficients()[2]);
  REQUIRE(ff.active());
  // The learned coefficients are those of the steering model's units; the EFC prior is
  // 20% low, which the same model undoes when the compensation is applied.
  CHECK(std::fabs(ff.coefficients()[1] - 0.8 * 5e-10) < 0.2 * 0.8 * 5e-10);
  // Measured: 2.41 us plain, 4.6 ns compensated (seed 7; 5.35 us and 78 ns before the
  // tempco bound, the differenced regression and the held reference).
  CHECK(std::fabs(plain) > 1e-6);
  CHECK(std::fabs(compensated) < 0.05 * std::fabs(plain));
}

TEST_CASE("gpsdo: EFC calibration by two code holds learns the true gain") {
  auto p = ocxo_params();
  p.warmup_amplitude = 0; // a warm oscillator
  clocksim::oscillator osc(p, 11);
  clocksim::gnss_receiver rx(receiver_params(true), 111);
  servo::efc_model model(0, (1 << 20) - 1, 0.8e-7); // the prior pull is 20% low
  efc_calibration cal({.code_min = 0, .code_max = (1 << 20) - 1});
  cal.start();
  bool done = false;
  int seconds = 0;
  for (std::int64_t k = 0; !done && seconds < 1000; ++k, ++seconds) {
    osc.step(1.0, 25.0, cal.code());
    const auto e = rx.pps(k);
    // The phase against GNSS, with the receiver's noise (as a capture would see it). The
    // simulated EFC responds at once; a real one settles, lagging the step down to the low
    // code and then the step up, so the first 10 s of each hold here carry a transient of
    // opposite sign that the procedure must not fit.
    const double lag = seconds < 130 ? 1e-7 : -1e-7;
    const double settling = seconds % 130 < 10 ? lag * (10 - seconds % 130) : 0.0;
    done = cal.step(
        e.valid ? std::optional<double>(osc.phase() - e.error + settling) : std::nullopt, model);
  }
  REQUIRE(done);
  CHECK(seconds == 2 * (10 + 120));
  CHECK_EQ(cal.learned(), 2);
  const double mid = 0.5 * ((1 << 20) - 1);
  const double half = mid;
  const double truth = p.efc1 / half; // d y / d code at mid-scale
  CHECK(std::fabs(model.gain_per_code(mid) - truth) < 0.01 * truth);
  CHECK(cal.state() == efc_calibration::phase::done);
}

TEST_CASE("gpsdo: EFC calibration without samples learns nothing") {
  servo::efc_model model(0, (1 << 20) - 1, 0.8e-7);
  const double before = model.gain_per_code(1 << 19);
  efc_calibration cal({.code_min = 0, .code_max = (1 << 20) - 1, .settle = 2, .hold = 4});
  CHECK(!cal.step(0.0, model)); // idle: nothing happens
  cal.start();
  int n = 0;
  while (!cal.step(std::nullopt, model))
    REQUIRE(++n < 100);
  CHECK_EQ(cal.learned(), 0);
  CHECK_EQ(model.gain_per_code(1 << 19), before);
}

namespace {
// The true EFC gain (d y / d code) of the twin's oscillator at a code.
double true_gain(const twin& d, double code) {
  return (d.osc.efc_frequency(code + 0.5) - d.osc.efc_frequency(code - 0.5));
}
} // namespace

// The phase-8 calibration held the code at two points with the loop paused. The dither
// measures the gain in lock: the loop keeps its lock, the output carries a few ns of
// triangle, and the model's gain (17.5% low here) comes within a few percent in steps of
// at most 5%. Measured (seed 7): 1.526e-13 to 1.833e-13 per code against 1.849e-13, rms
// 2.56 ns dithered against 2.13 ns quiet.
TEST_CASE("gpsdo: an EFC dither learns the gain while the loop stays locked") {
  twin d(7, true, config(true));
  for (int s = 0; s < 4 * 3600; ++s)
    d.step();
  REQUIRE(d.disc.current_mode() == mode::lock);
  std::vector<double> quiet;
  for (int s = 0; s < 3600; ++s) {
    d.step();
    quiet.push_back(d.true_error());
  }
  const double before = d.efc.gain_per_code(d.code);
  const double truth = true_gain(d, d.code);
  efc_dither dither({});
  d.dither = &dither;
  dither.start(d.code, d.efc);
  REQUIRE(dither.running());
  std::vector<double> dithered;
  bool stayed = true;
  double first = 0.0; // the first estimate, from 32 periods with the model 17.5% low
  for (int s = 0; s < 6 * 32 * 120; ++s) {
    const auto out = d.step();
    if (first == 0.0 && dither.learned() == 1)
      first = dither.last_gain();
    if (stayed && out.m != mode::lock)
      std::printf("left lock at %d (fault %d)\n", s, static_cast<int>(out.last_fault));
    stayed = stayed && out.m == mode::lock;
    dithered.push_back(d.true_error());
  }
  const double after = d.efc.gain_per_code(d.code);
  std::printf("EFC dither: gain %.4g -> %.4g (truth %.4g), %d estimates, first %.4g, last %.4g; "
              "rms %.3g s quiet, %.3g s dithered; %lld periods used, %lld discarded\n",
              before, after, truth, dither.learned(), first, dither.last_gain(), rms(quiet),
              rms(dithered), static_cast<long long>(dither.periods_used()),
              static_cast<long long>(dither.periods_discarded()));
  CHECK(std::fabs(before - truth) > 0.15 * truth); // the prior is 20% low
  // Unbiased while the model is wrong: regressed on the whole code, not the square wave
  // alone (which the loop partly steers back with the wrong model: 7% low).
  CHECK(std::fabs(first - truth) < 0.04 * truth);
  // A period with a sample the monitor refused is discarded: its gate passes 1e-4 of
  // good samples as outliers, about 2 in these 23040 s.
  CHECK_EQ(dither.periods_used() + dither.periods_discarded(), 6 * 32);
  CHECK(dither.periods_discarded() <= 5);
  CHECK(dither.learned() >= 5);
  CHECK(std::fabs(after - truth) < 0.03 * truth);
  CHECK(stayed);
  CHECK(rms(dithered) < 4e-9);
  // Stopping returns the code to the loop's own.
  d.step(); // the period in flight
  dither.stop();
  d.step();
  CHECK(!dither.running());
  CHECK_EQ(d.reported_offset, 0.0);
  // Nothing of the dither is left for the loop to leave alone, whatever the model
  // learned in between.
  CHECK(std::fabs(d.disc.perturbation()) < 1e-16);
}

// A period with a sample the loop did not use (an outlier, an outage) is discarded whole:
// the template is orthogonal to a line only over a complete period.
TEST_CASE("gpsdo: an EFC dither discards periods with missing samples") {
  servo::efc_model model(0, (1 << 20) - 1, 1e-7);
  efc_dither dither({.amplitude = 1e-10, .half_period = 4, .windows = 2});
  const double g = model.gain_per_code(1 << 19);
  const double change = dither.start(1 << 19, model);
  CHECK(change < 0.0);
  CHECK_EQ(dither.offset(), change);
  // A synthetic gain 10% above the model's, no noise; one sample missing in the second
  // period, so it takes three periods to collect two.
  double phase = 0.0, d_int = 0.0;
  for (int s = 0; s < 3 * 8; ++s) {
    d_int += dither.offset();
    phase = 1.1 * g * d_int + 1e-9 + 2e-12 * s; // plus an offset and a frequency
    const bool missing = s == 11;
    dither.step(missing ? std::nullopt : std::optional<double>(phase), 1 << 19, model);
  }
  CHECK_EQ(dither.periods_used(), 2);
  CHECK_EQ(dither.periods_discarded(), 1);
  CHECK_EQ(dither.learned(), 1);
  CHECK(std::fabs(dither.last_gain() - 1.1 * g) < 1e-6 * g);
}

// A loop that partly steers the dither back (here 30% of it, as one told of the dither
// with applied() would) moves the code in step with it: the gain is regressed on the
// whole code's integral, so that does not bias it (on the square wave alone: 0.7 g).
TEST_CASE("gpsdo: an EFC dither regresses on the whole code") {
  servo::efc_model model(0, (1 << 20) - 1, 1e-7);
  efc_dither dither({.amplitude = 1e-10, .half_period = 5, .windows = 3});
  const double g = model.gain_per_code(1 << 19);
  dither.start(1 << 19, model);
  double phase = 0.0, code = 1 << 19;
  for (int s = 0; s < 3 * 10; ++s) {
    code = (1 << 19) - 0.3 * dither.offset() + 0.01 * s; // fights it, and wanders
    phase += 1.2 * g * (code + dither.offset() - (1 << 19));
    dither.step(phase, code, model);
  }
  CHECK_EQ(dither.learned(), 1);
  CHECK(std::fabs(dither.last_gain() - 1.2 * g) < 1e-6 * g);
}

// P13T-10: a gain that changes long after start (the EFC's aging) is followed within a
// few memories, not diluted by every earlier period (with memory 0: 1.167 g here).
TEST_CASE("gpsdo: an EFC dither forgets old periods and follows a changed gain") {
  servo::efc_model model(0, (1 << 20) - 1, 1e-7);
  efc_dither dither({.amplitude = 1e-10, .half_period = 4, .windows = 1, .memory = 4});
  const double g = model.gain_per_code(1 << 19);
  dither.start(1 << 19, model);
  double phase = 0.0;
  // 40 estimates (one period of 8 s each) at 1.1 g, then 20 at 1.3 g.
  for (int s = 0; s < 60 * 8; ++s) {
    phase += (s < 40 * 8 ? 1.1 : 1.3) * g * dither.offset();
    dither.step(phase, 1 << 19, model);
  }
  CHECK_EQ(dither.learned(), 60);
  CHECK(std::fabs(dither.last_gain() - 1.3 * g) < 0.01 * g);
}

// No usable gain in the model (a pull of 0): the dither does not start.
TEST_CASE("gpsdo: an EFC dither does not start without a usable model gain") {
  servo::efc_model model(0, (1 << 20) - 1, 0.0);
  efc_dither dither({});
  CHECK_EQ(dither.start(1 << 19, model), 0.0);
  CHECK(!dither.running());
  CHECK_EQ(dither.step(0.0, 1 << 19, model), 0.0);
}

TEST_CASE("gpsdo: the steering ledger recovers the free-running phase") {
  twin d(6, true, config(true));
  for (int s = 0; s < 3 * 3600; ++s)
    d.step();
  // Free-running phase: the oscillator's phase minus what the EFC contributed. The ledger
  // knows the steering only through the EFC model, whose gain is 20% low here, so it
  // matches the truth to that error of the integrated steering, and no better: the
  // holdover backtest is as good as the actuator model (servo's efc_model learns it).
  const double truth_free = d.osc.phase() - d.free_integral;
  const double ledger_free = d.ledger.free_phase(d.osc.phase());
  CHECK(std::fabs(ledger_free - truth_free) < 0.3 * std::fabs(d.free_integral));
  CHECK(std::fabs(ledger_free - truth_free) > 0.1 * std::fabs(d.free_integral));
}
