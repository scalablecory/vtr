// The GPSDO HAT closed loop on its twin (hat.hpp; plan/adhoc/gpsdo-hat.md item L8): the
// firmware's measurement and control path, as the composition (item F3) will run it, from
// power-on to lock, held, and through each fault. Each second the twin's converter bytes
// go through gpsdo's capture path (decode_result, tdc_converter, code_density, pps_phase,
// frequency_phase), the disciplining loop (discipline, told the OCXO's TMP117 reading)
// asks for a frequency change, and the two-DAC actuator (servo, L5) turns the total into
// codes, learning its coarse-to-fine ratio from the TCXO-measured frequency around each
// recentring step.
//
// Every threshold comes from the model's own figures (the twin's parameters and the
// filter's covariance) or the profile's error budget, with the margin stated where it is
// set; none is a single run's result.
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <vtr/clocksim/hat.hpp>
#include <vtr/gpsdo/capture.hpp>
#include <vtr/gpsdo/characterize.hpp>
#include <vtr/gpsdo/clock_ensemble.hpp>
#include <vtr/gpsdo/discipline.hpp>
#include <vtr/gpsdo/pps.hpp>
#include <vtr/servo/two_dac.hpp>
#include <vtr/stability/total.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::gpsdo;
using clocksim::gpsdo_hat;
using clocksim::hat_event;
using clocksim::hat_input;
using clocksim::hat_params;
using clocksim::hat_second;

namespace {

constexpr double ref_hz = 10e6;
const converter_config conv_cfg{100'000, 24, 15, 0};

// The twin's hardware: the HAT as designed (hat_defaults()), with a salvaged OCXO whose
// EFC gain is 15% below the 1 ppm/V the firmware assumes.
hat_params hardware() {
  hat_params p = clocksim::hat_defaults();
  p.efc_gain = 0.85e-6;
  return p;
}

// The receiver's measurement noise after qErr, and the converter's: the filter's r.
double measurement_variance(const hat_params& p) {
  const double tdc = p.tdc[0].noise / ref_hz;
  return p.receiver.noise * p.receiver.noise + p.receiver.qerr_noise * p.receiver.qerr_noise +
         tdc * tdc;
}

// The filter's model of the OCXO: its white FM, and a random walk FM that matches its
// flicker floor (AVAR f^2) at the loop time constant (q2 tau / 3 = f^2), as gpsdo_test does.
discipline_config loop_config(const hat_params& p) {
  discipline_config c;
  c.tc_lock = 1000.0;
  const double f = p.ocxo.flicker_fm;
  c.ocxo = {0.0, p.ocxo.noise.q1, 3 * f * f / c.tc_lock, 1e-36};
  c.measurement_variance = measurement_variance(p);
  c.tc_acquire = 30.0;
  c.max_steer = 1e-6;
  // Biases that do not average: the converter's INL and gain error (50 ps).
  c.monitor.bias_allowance = 50e-12;
  // The step detector's CUSUM (allowance k = 0.5 sigma) false-alarms on white innovations
  // once in about (e^(2k b) - 2k b - 1) / (2k^2) / 2 samples per side pair, b = h + 1.166
  // (Siegmund): the default h = 8 is about 9600 s at 1 Hz, nine false steps a day, each a
  // quarantine and a holdover. h = 15 makes it about 1e7 s (116 days); a step is still
  // caught within a few samples once it is several sigma, and a real one that large is an
  // outlier run first.
  c.monitor.cusum_h = 15.0;
  // The OCXO and the reference move with temperature (2e-11/K and 4.4e-12/K at 2.2 V): a
  // bound of about twice their sum (decision 0055).
  c.tempco_bound = 5e-11;
  return c;
}

// The two-DAC actuator from the design values (notes_ocxo.md): a = 100 k / 101 k, fine
// gain K vref / 2^16 (1 - a) at the assumed 1 ppm/V, ratio a / (1 - a) = 100. Both paths
// share the RC (21 ms), so a coarse step and its fine compensation arrive together:
// tau_coarse 0.
servo::two_dac_config actuator_config(std::int64_t coarse_start) {
  servo::two_dac_config c;
  c.coarse_min = 0;
  c.coarse_max = 65535;
  c.coarse_start = coarse_start;
  c.fine_min = 0;
  c.fine_max = 65535;
  const double a = 100.0 / 101.0;
  c.fine_gain = 1e-6 * 4.096 / 65536.0 * (1 - a);
  c.fine_gain_uncertainty = 0.3;
  c.ratio = a / (1 - a);
  c.ratio_sigma = 0.5; // 0.1 % resistors and the DACs' gain errors
  c.tau_coarse = 0.0;
  c.margin = 0.25;
  c.excursion_bound = 1e-11;
  c.window = 60.0;
  c.max_coarse_step = 64;
  return c;
}

// The stored centre: the coarse code that puts the pin at the factory's EFC voltage with
// the fine DAC at mid-scale. The factory figure is 20 mV off (a year's aging, 1.7e-8 at
// the true gain): beyond the recentring trigger, so the coarse DAC has to move.
std::int64_t stored_centre(const hat_params& p) {
  const double a = 100.0 / 101.0;
  const double v = p.efc_nominal + 20e-3;
  return std::llround((v - (1 - a) * p.efc.vref * 32768.0 / 65536.0) / (a * p.efc.vref) * 65536.0);
}

std::uint16_t clamp16(std::int64_t c) {
  return static_cast<std::uint16_t>(c < 0 ? 0 : (c > 65535 ? 65535 : c));
}

// The firmware's loop for one second of the twin.
struct firmware {
  tdc_converter conv{conv_cfg};
  code_density<1024> cal{density_config{100'000, std::uint64_t{1} << 24, std::uint64_t{1} << 28}};
  pps_phase<24> pps;
  frequency_phase tcxo;
  discipline disc;
  servo::two_dac_actuator<1> act;
  bool use_qerr = true;
  double steer = 0.0;    // the total correction requested of the actuator
  double realized = 0.0; // what its model says the codes give
  bool have_tcxo = false;
  std::uint32_t tcxo_segment = 0;
  double tcxo_last = 0.0;
  std::uint64_t pps_refused = 0, pps_used = 0;
  discipline_output out{};
  bool calibrated = false;
  std::int64_t calibrate_at = 1800;     // s after power-on
  phase_sample last_pps{}, last_tcxo{}; // local minus GNSS, local minus TCXO
  double last_applied = 0.0;

  firmware(const hat_params& p, double delay)
      : pps(pps_config{10'000'000, delay, 1e-4}), tcxo(tcxo_config()), disc(loop_config(p)),
        act(actuator_config(stored_centre(p))) {}

  static frequency_config tcxo_config() {
    frequency_config c;
    c.period_num = 5; // 12 MHz on 10 MHz
    c.period_den = 6;
    c.max_offset = 2e-6;
    c.noise = 1e-9;
    return c;
  }

  std::optional<ref_time> time_of(const hat_event& e) {
    const std::span<const std::uint8_t, 6> b(e.result);
    const auto raw = decode_result(b, conv_cfg);
    if (!raw)
      return std::nullopt;
    if (e.input == hat_input::tcxo)
      cal.add(raw->stop); // uncorrelated with the reference: the code-density histogram
    const auto t = conv.convert(*raw, {e.earliest, e.span}, cal);
    return t ? std::optional<ref_time>(*t) : std::nullopt;
  }

  // The second's record in; the codes for the next second out.
  servo::two_dac_codes second(const hat_second& r) {
    // The TCXO: its phase at the second's last pick; the OCXO-TCXO frequency over the
    // second is what the actuator learns its ratio from.
    std::optional<double> tcxo_phase;
    bool reanchored = false;
    phase_sample s;
    for (const hat_event& e : r.events()) {
      const auto t = time_of(e);
      if (e.input == hat_input::tcxo && t) {
        const input_phase ph = tcxo.add(*t);
        if (ph.valid) {
          if (ph.segment != tcxo_segment) { // re-anchored: the phase is not continuous
            tcxo_segment = ph.segment;
            have_tcxo = false;
            reanchored = true;
          }
          tcxo_phase = ph.phase;
        }
      } else if (e.input == hat_input::gnss_pps) {
        if (t) {
          const std::optional<double> qerr =
              use_qerr && r.qerr_valid ? std::optional<double>(r.qerr) : std::nullopt;
          s = pps.add(*t, r.second, qerr);
        } else {
          ++pps_refused;
        }
      }
    }
    if (r.second % 60 == 0)
      cal.update();
    // The ratio is learned only while the loop's own steering is quiet (warm-up, lock):
    // the fit subtracts the fine codes at the assumed fine gain, so while the loop pulls
    // in, the gain's error leaks the pull-in into the fit.
    if (tcxo_phase) {
      if (have_tcxo && (out.m == mode::warmup || out.m == mode::lock))
        act.observe(*tcxo_phase - tcxo_last);
      tcxo_last = *tcxo_phase;
      have_tcxo = true;
    }
    // Late in the warm-up (the OCXO's decay nearly gone, the loop not yet steering), one
    // deliberate coarse step teaches the actuator its ratio from a clean record. It goes
    // the way the loop will steer (against the estimated frequency), so the fine DAC, which
    // compensates it, starts the acquisition with its span ahead of it.
    if (!calibrated && out.m == mode::warmup && r.second >= calibrate_at) {
      const servo::two_dac_config ac = actuator_config(0);
      const double dc = -out.frequency / (ac.fine_gain * ac.ratio);
      calibrated = act.calibrate(dc > 0 ? static_cast<std::int64_t>(dc) + 1
                                        : static_cast<std::int64_t>(dc) - 1);
    }
    pps_used += s.valid ? 1 : 0;
    out = disc.update(s, clocksim::tmp117_celsius(r.tmp117[0]));
    steer += out.request;
    const servo::two_dac_codes codes = act.update(steer, 1.0);
    const double now = act.realized();
    disc.applied(now - realized);
    // The second's samples and steering, for an ensemble or a characterizer alongside.
    last_pps = s;
    last_tcxo = {tcxo_phase.has_value() && !reanchored, r.second, tcxo_phase.value_or(0.0)};
    last_applied = now - realized;
    realized = now;
    return codes;
  }
};

// The HAT and its firmware, with the truth the output is judged against.
struct device {
  gpsdo_hat hat;
  firmware fw;
  // The firmware's timescale is anchored at its first accepted PPS edge: the output's
  // true error is x_o - (x_o + e + channel delay at that edge) + its phase steps.
  bool anchored = false;
  double anchor = 0.0;
  double channel_delay;

  explicit device(std::uint64_t seed, const hat_params& p = hardware())
      : hat(p, seed), fw(p, p.receiver.bias + p.tdc[0].offset / ref_hz),
        channel_delay(p.tdc[0].offset / ref_hz) {
    hat.write_dacs(0, 0); // power-up: both DACs at code 0 until the firmware's first write
    const auto c = fw.act.last();
    hat.write_dacs(clamp16(c.coarse), clamp16(c.fine)); // the stored centre
  }

  const discipline_output& step() {
    const hat_second& r = hat.step();
    const auto codes = fw.second(r);
    hat.write_dacs(clamp16(codes.coarse), clamp16(codes.fine));
    if (!anchored && fw.out.used) {
      anchored = true;
      anchor = r.truth.ocxo_phase + r.truth.pps_error + channel_delay;
    }
    return fw.out;
  }
  // The output's true error against GNSS time, s.
  [[nodiscard]] double error() const {
    return hat.last().truth.ocxo_phase - anchor + fw.disc.output_offset();
  }
};

double rms(const std::vector<double>& v) {
  double s = 0;
  for (const double x : v)
    s += x * x;
  return std::sqrt(s / static_cast<double>(v.size()));
}
double mean(const std::vector<double>& v) {
  double s = 0;
  for (const double x : v)
    s += x;
  return s / static_cast<double>(v.size());
}
// Overlapping ADEV of a phase record (s), exactly on femtosecond integers.
double adev(const std::vector<double>& phase, std::uint64_t m) {
  std::vector<std::int64_t> fs(phase.size());
  for (std::size_t i = 0; i < phase.size(); ++i)
    fs[i] = std::llround(phase[i] * 1e15);
  return std::sqrt(stability::avar(fs, m, 1'000'000'000'000'000)->to_double());
}

// The free-running OCXO's AVAR (white FM, flicker floor, random walk).
double ocxo_avar(const hat_params& p, double tau) {
  return p.ocxo.noise.q1 / tau + p.ocxo.flicker_fm * p.ocxo.flicker_fm + p.ocxo.noise.q2 * tau / 3;
}

// The predicted lock time. Warm-up ends when the frequency estimate moved by less than
// warmup_drift per second over 600 s: for y = A exp(-t / T) that is
// A exp(-t / T) (e^(600 / T) - 1) / 600 < warmup_drift, plus up to a minute (the history
// is sampled once a minute). Then acquire: the first phase is stepped out, the frequency
// (the stored centre's 1.7e-8, slewed at up to 1e-9/s) pulled in within ten tc, and the
// lock criteria held for lock_dwell seconds.
double predicted_lock(const hat_params& p, const discipline_config& c) {
  const double a = p.ocxo.warmup_amplitude, t = p.ocxo.warmup_time;
  const double warm =
      t * std::log(a * std::expm1(600.0 / t) / (600.0 * c.warmup_drift)); // the decay
  return warm + 60.0 + 10 * c.tc_acquire + c.lock_dwell;                  // minute, pull-in, dwell
}

constexpr std::uint64_t seed = 31;
constexpr int lock_run = 3 * 3600;

// A device locked for an hour after its power-on, built once, copied by the tests.
struct locked_device {
  device d{seed};
  std::int64_t locked_at = -1;
};
const locked_device& locked() {
  static const locked_device ld = [] {
    locked_device l;
    for (int s = 0; s < lock_run; ++s) {
      const auto& out = l.d.step();
      if (out.m == mode::lock && l.locked_at < 0)
        l.locked_at = s;
    }
    return l;
  }();
  return ld;
}

// The locked statistics over four hours, from the shared start.
struct lock_stats {
  std::vector<double> err;
  bool stayed = true;
  double sigma_phase = 0.0;
};
const lock_stats& stats() {
  static const lock_stats st = [] {
    lock_stats s;
    device d = locked().d;
    for (int k = 0; k < 4 * 3600; ++k) {
      s.stayed = s.stayed && d.step().m == mode::lock;
      s.err.push_back(d.error());
    }
    s.sigma_phase = d.fw.out.sigma_phase;
    return s;
  }();
  return st;
}

// The steady phase rms the loop should give: the receiver's white PM averaged over the
// loop time constant (a first-order average of T samples: r / 2T) and the OCXO's wander
// the loop leaves within T (TVAR = T^2 AVAR(T) / 3, white and flicker FM).
double predicted_rms(const hat_params& p, const discipline_config& c) {
  const double t = c.tc_lock;
  return std::sqrt(c.measurement_variance / (2 * t) + t * t * ocxo_avar(p, t) / 3);
}

} // namespace

TEST_CASE("hat loop: from power-on the OCXO warms, acquires and locks within the theory") {
  const auto& l = locked();
  const hat_params p = hardware();
  const discipline_config c = loop_config(p);
  const double pred = predicted_lock(p, c);
  std::printf("lock at %lld s (predicted %.0f s); EFC %.4f V, codes %u / %u, ratio %.3f +/- %.3f "
              "after %llu steps\n",
              static_cast<long long>(l.locked_at), pred, l.d.hat.last().truth.efc_voltage,
              l.d.hat.coarse_code(), l.d.hat.fine_code(), l.d.fw.act.ratio(),
              l.d.fw.act.ratio_sigma(), static_cast<unsigned long long>(l.d.fw.act.steps()));
  REQUIRE(l.locked_at > 0);
  // Never before the warm-up minimum plus the dwell; not later than the prediction plus
  // one warm-up time constant (the estimate's noise moves the settling by about that).
  CHECK(l.locked_at >= c.warmup_min + c.lock_dwell);
  CHECK(static_cast<double>(l.locked_at) < pred + p.ocxo.warmup_time);
  CHECK(l.d.fw.disc.current_mode() == mode::lock);
  CHECK_EQ(l.d.fw.pps_refused, 0u);
  // The warm-up's calibration step taught the actuator the true coarse-to-fine ratio (the
  // resistors' and the DACs' gains at the reference's temperature) within 3 sigma.
  const double a = l.d.hat.efc().weight(l.d.hat.last().truth.temperature[2]);
  const double truth = a / (1 - a) * (1 + p.efc.coarse_gain) / (1 + p.efc.fine_gain);
  CHECK(l.d.fw.act.ratio_updates() >= 1);
  CHECK(std::fabs(l.d.fw.act.ratio() - truth) < 3 * l.d.fw.act.ratio_sigma());
  CHECK(l.d.fw.act.ratio_sigma() < actuator_config(0).ratio_sigma);
}

TEST_CASE("hat loop: locked, the phase against true time is within the budget's averaging") {
  const auto& s = stats();
  const hat_params p = hardware();
  const discipline_config c = loop_config(p);
  const double pred = predicted_rms(p, c);
  const double r = rms(s.err), m = mean(s.err);
  // The mean of a record whose correlation time is about the loop's tc: N / 2tc
  // independent samples.
  const double n_eff = static_cast<double>(s.err.size()) / (2 * c.tc_lock);
  std::printf("locked 4 h: phase rms %.2f ns (predicted %.2f ns), mean %.2f ns (3 sigma %.2f "
              "ns), filter sigma %.2f ns\n",
              r * 1e9, pred * 1e9, m * 1e9, 3 * pred / std::sqrt(n_eff) * 1e9, s.sigma_phase * 1e9);
  CHECK(s.stayed);
  // The prediction adds the two parts as if independent and ignores the steering's own
  // lag: a factor of two covers both. The budget's per-pulse receiver error is 13.6 ns.
  CHECK(r < 2 * pred);
  CHECK(r < p.receiver.noise);
  // No bias: without qErr the sawtooth's mean (half a 15.3 ns tick) would remain.
  CHECK(std::fabs(m) < 3 * pred / std::sqrt(n_eff));
}

TEST_CASE("hat loop: locked, the ADEV follows the OCXO below tc and the GNSS bound above") {
  const auto& s = stats();
  const hat_params p = hardware();
  const discipline_config c = loop_config(p);
  for (const std::uint64_t m : {1u, 10u, 100u, 1000u}) {
    const double tau = static_cast<double>(m);
    const double got = adev(s.err, m);
    const double free = std::sqrt(ocxo_avar(p, tau));
    const double gnss = std::sqrt(3 * c.measurement_variance) / tau;
    std::printf("ADEV(%4llu s) = %.3g (free OCXO %.3g, GNSS %.3g)\n",
                static_cast<unsigned long long>(m), got, free, gnss);
    if (m <= 100) {
      // Below the loop's tc the output is the OCXO: its model ADEV, within the estimate's
      // spread (14400 samples: a few % at 1 s, about 15% at 100 s) and the flicker
      // generator's factor of 1.5 (clocksim's README). At tc / 10 the loop already takes
      // out some of the flicker: the lower bound there is a factor of 2.
      CHECK(got > free / (m < 100 ? 1.5 : 2.0));
      CHECK(got < free * 1.5);
    } else {
      // At tc the loop hands over to GNSS: no worse than the two combined, with the
      // estimate's 40% at 14 samples of tau.
      CHECK(got < 1.4 * std::hypot(free, gnss));
    }
  }
}

TEST_CASE("hat loop: a two-hour GNSS outage drifts within the filter's 3 sigma and recovers") {
  device d = locked().d;
  for (int s = 0; s < 3600; ++s)
    d.step();
  REQUIRE(d.fw.disc.current_mode() == mode::lock);
  const double start = d.error();
  const double bound = 3 * d.fw.disc.holdover_sigma(7200.0);
  const std::int64_t k = d.hat.now() + 1;
  d.hat.receiver().add_outage(k, k + 7200);
  bool entered = false;
  for (int s = 0; s < 7200; ++s)
    entered = d.step().m == mode::holdover || entered;
  const double drift = d.error() - start;
  std::printf("holdover 2 h: drift %.1f ns (3 sigma %.1f ns)\n", drift * 1e9, bound * 1e9);
  CHECK(entered);
  CHECK(std::fabs(drift) < bound);
  bool stepped = false;
  int to_lock = -1;
  for (int s = 0; s < 3 * 3600; ++s) {
    const auto& out = d.step();
    stepped = stepped || out.phase_step != 0.0;
    if (out.m == mode::lock && to_lock < 0)
      to_lock = s;
  }
  // Recovery slews the phase out (never a step) and locks again.
  CHECK(!stepped);
  CHECK(to_lock > 0);
  CHECK(d.fw.disc.current_mode() == mode::lock);
  CHECK(std::fabs(d.error()) < 2 * predicted_rms(hardware(), loop_config(hardware())) * 3);
}

TEST_CASE("hat loop: a receiver time jump is quarantined, then followed without a phase step") {
  device d = locked().d;
  const double jump = 300e-9;
  d.hat.receiver().add_jump(d.hat.now() + 1, jump);
  bool saw_step = false, stepped = false;
  double max_freq = 0;
  for (int s = 0; s < 3 * 3600; ++s) {
    const auto& out = d.step();
    saw_step = saw_step || out.last_fault == fault::step;
    stepped = stepped || out.phase_step != 0.0;
    max_freq = std::fmax(max_freq, std::fabs(out.frequency));
  }
  const double pred = predicted_rms(hardware(), loop_config(hardware()));
  std::printf("jump: settled %.1f ns from the new GNSS time, max frequency %.3g\n",
              (d.error() + jump) * 1e9, max_freq);
  CHECK(saw_step);
  CHECK(!stepped);
  CHECK(d.fw.disc.current_mode() == mode::lock);
  // The receiver now reports jump late: the output follows it, to 3 sigma of the lock.
  CHECK(std::fabs(d.error() + jump) < 3 * 2 * pred);
  // Reacquired at the new offset and slewed out in recovery: the frequency peaks near
  // jump / tc_recovery (a factor of two for the state feedback's overshoot and the
  // estimate's noise), far below the recovery limit.
  const discipline_config c = loop_config(hardware());
  CHECK(max_freq < 2 * jump / c.tc_recovery);
  CHECK(max_freq < c.recovery_max_freq);
}

// A 3 K ambient step: the OCXO's flank follows in 900 s (2e-11/K) and the reference in
// 300 s (2 ppm/K of the 2.2 V pin at the true gain), so the free frequency moves by
// dy = 3 (2e-11 + 2e-6 V K) in about the loop's tc. A type-2 loop of time constant T
// leaves a phase excursion below dy T.
TEST_CASE("hat loop: a temperature step keeps lock with an excursion within dy T") {
  device d = locked().d;
  const hat_params p = hardware();
  const discipline_config c = loop_config(p);
  std::vector<double> before;
  for (int s = 0; s < 1800; ++s) {
    d.step();
    before.push_back(d.error());
  }
  const double base = mean(before), noise = rms(before);
  const double dT = 3.0;
  d.hat.thermal().add_step(d.hat.thermal().time() + 1, dT);
  const double dy = dT * (p.ocxo.temp_coeff + p.efc.vref_tempco * p.efc_nominal * p.efc_gain);
  bool stayed = true;
  double worst = 0;
  for (int s = 0; s < 3 * 3600; ++s) {
    stayed = stayed && d.step().m == mode::lock;
    worst = std::fmax(worst, std::fabs(d.error() - base));
  }
  std::printf("temperature step %.0f K: dy %.3g, worst excursion %.1f ns (bound %.1f ns)\n", dT, dy,
              worst * 1e9, (dy * c.tc_lock + 4 * noise) * 1e9);
  CHECK(stayed);
  CHECK(worst < dy * c.tc_lock + 4 * noise);
}

// TDC1 (the GNSS PPS and the TCXO) stuck for ten minutes: every result is refused by the
// capture path (its REFID is stale against the coarse window), so nothing reaches the
// filter; the loop holds over and recovers when the converter returns.
TEST_CASE("hat loop: a stuck converter is refused, held over and recovered") {
  device d = locked().d;
  const std::uint64_t refused0 = d.fw.pps_refused, used0 = d.fw.pps_used;
  const double start = d.error();
  d.hat.set_converter_fault(1, clocksim::converter_fault::stuck);
  bool held = false;
  for (int s = 0; s < 600; ++s)
    held = d.step().m == mode::holdover || held;
  const double bound = 3 * d.fw.disc.holdover_sigma(600.0);
  std::printf("stuck converter: %llu PPS refused, drift %.1f ns (3 sigma %.1f ns)\n",
              static_cast<unsigned long long>(d.fw.pps_refused - refused0),
              (d.error() - start) * 1e9, bound * 1e9);
  CHECK_EQ(d.fw.pps_refused - refused0, 600u);
  CHECK_EQ(d.fw.pps_used, used0);
  CHECK(held);
  CHECK(std::fabs(d.error() - start) < bound + 4 * rms(stats().err));
  d.hat.set_converter_fault(1, clocksim::converter_fault::none);
  for (int s = 0; s < 2 * 3600; ++s)
    d.step();
  CHECK(d.fw.disc.current_mode() == mode::lock);
}

// The OCXO's frequency jumps by 1e-10: the loop removes it with a phase excursion below
// dy T (a type-2 loop of time constant T) and stays or returns to lock.
TEST_CASE("hat loop: an OCXO frequency step is pulled back within dy T") {
  device d = locked().d;
  const discipline_config c = loop_config(hardware());
  std::vector<double> before;
  for (int s = 0; s < 1800; ++s) {
    d.step();
    before.push_back(d.error());
  }
  const double base = mean(before), noise = rms(before);
  const double dy = 1e-10;
  d.hat.ocxo_frequency_step(dy);
  double worst = 0;
  for (int s = 0; s < 3 * 3600; ++s) {
    d.step();
    worst = std::fmax(worst, std::fabs(d.error() - base));
  }
  std::printf("OCXO step %.0e: worst excursion %.1f ns (bound %.1f ns), mode %d\n", dy, worst * 1e9,
              (dy * c.tc_lock + 4 * noise) * 1e9, static_cast<int>(d.fw.disc.current_mode()));
  CHECK(worst < dy * c.tc_lock + 4 * noise);
  CHECK(d.fw.disc.current_mode() == mode::lock);
  CHECK(std::fabs(d.error() - base) < 4 * noise);
}

// The firmware's GNSS and TCXO samples into the N-clock ensemble (GNSS a calibrated
// reference, the TCXO an oscillator) and the characterizer, with the loop's steering
// told to both. The ensemble's estimate of the OCXO against GNSS stays within 3 sigma of
// its own covariance (99.7% of seconds for a consistent model; the filter's random walk
// stands in for the flicker, so 99%), and the three-cornered hat finds the receiver's
// white PM and the OCXO-TCXO pair's 1 s AVAR from the records alone.
//
// The converters here have their code-density tables trained (no gain error or INL left
// above the noise). Untrained, the gain error and INL are not white on the TCXO channel:
// its fraction of the reference period advances by a nearly constant 0.2 a second (the
// two clocks' 1.2e-7 beat), so they repeat as a pattern, and in this twin they raise the
// channel's 1 s AVAR from 3.0e-21 to 6.5e-21 until the table is trained (about 46 hours
// at 100 arms a second; the plan's capture hazard).
TEST_CASE("hat loop: the ensemble and the characterizer agree with the twin's clocks") {
  hat_params p = hardware();
  for (auto& t : p.tdc)
    t.gain = t.inl1 = t.inl64 = 0.0;
  device d{seed, p};
  for (int s = 0; s < lock_run; ++s)
    d.step();
  REQUIRE(d.fw.disc.current_mode() == mode::lock);
  const discipline_config dc = loop_config(p);
  // The TCXO's sample: one edge's converter noise, as white PM.
  const double tdc = p.tdc[2].noise / ref_hz;
  const double r_tcxo = tdc * tdc;
  clock_ensemble_config<2> c;
  c.local = dc.ocxo;
  c.members[0].role = member_role::reference;
  c.members[0].variance = dc.measurement_variance;
  c.members[1].role = member_role::oscillator;
  c.members[1].variance = r_tcxo;
  const double ft = p.tcxo.flicker_fm;
  c.members[1].noise = {0.0, p.tcxo.noise.q1, 3 * ft * ft / dc.tc_lock, 0.0};
  c.members[1].frequency_variance = 1e-12;
  c.monitor = dc.monitor;
  clock_ensemble<2> ens(c);
  auto ch = std::make_unique<characterizer<2, 6>>();
  int inside = 0, n = 0;
  for (int s = 0; s < 4 * 3600; ++s) {
    d.step();
    const std::array<phase_sample, 2> z{d.fw.last_pps, d.fw.last_tcxo};
    ens.update(z);
    ens.applied_local(d.fw.last_applied);
    ch->add(z);
    ch->applied_local(d.fw.last_applied);
    if (s >= 3600) { // after the ensemble's own first hour
      const double truth = d.error() - d.fw.disc.output_offset(); // local minus GNSS
      const ensemble_time t = ens.time();
      inside += std::fabs(t.phase - truth) < 3 * std::sqrt(t.covariance(0, 0)) ? 1 : 0;
      ++n;
    }
  }
  const characterizer<2, 6>::mask all{true, true, true};
  const auto fg = ch->fit(1, all);
  const double pair = ch->pair_avar(0, 2, 0);
  const double pair_model = ocxo_avar(p, 1.0) + p.tcxo.noise.q1 + ft * ft + 3 * r_tcxo;
  std::printf("ensemble: %d of %d s within 3 sigma; GNSS r %.3g (model %.3g); OCXO-TCXO AVAR(1 s) "
              "%.3g (model %.3g)\n",
              inside, n, fg.noise.r, dc.measurement_variance, pair, pair_model);
  CHECK(inside >= 0.99 * n);
  REQUIRE(fg.ok);
  // 14400 samples: the white PM level to a few %; 15% allows the fit's other terms.
  CHECK(std::fabs(fg.noise.r / dc.measurement_variance - 1) < 0.15);
  // The pair's 1 s AVAR: the estimate's 2% spread and the flicker generator's factor of
  // 1.5 on the flicker's 5% share.
  CHECK(std::fabs(pair / pair_model - 1) < 0.1);
}
