// The measurement core of the GPSDO HAT firmware (plan/adhoc/gpsdo-hat.md item F3):
// captures to the loop to the actuator, one second at a time, with no board in it.
//
// During a second the composition hands it each edge the converters measured, paired
// with the coarse window the PIO gave it (edge()). At the second's end (end_second()),
// after the receiver's report of the second's PPS, it runs the second:
//   - the converter results become reference time (gpsdo::tdc_converter), through each
//     converter's code-density table, which the TCXO's edges (uncorrelated with the
//     reference) train;
//   - the GNSS PPS becomes a phase sample with the receiver's qErr (gpsdo::pps_phase);
//   - the TCXO's edges are unwrapped (gpsdo::frequency_phase): its phase is the ensemble's
//     second member and its frequency over the second what the actuator learns its
//     coarse-to-fine ratio from;
//   - the disciplining loop (gpsdo::discipline, told the OCXO's temperature) asks for a
//     frequency change, and the two-DAC actuator (servo::two_dac_actuator) turns the total
//     into codes;
//   - the N-clock ensemble (gpsdo::clock_ensemble: GNSS and the TCXO against the OCXO)
//     runs alongside, told the loop's steering, for the host's epoch report and the
//     ensemble outputs (item L6);
//   - the Pi's clock is counted (pi_clock.hpp), and where the count stood when the second
//     began in ensemble time goes to the host.
// The L8 findings it applies: the actuator learns its ratio only in warm-up and lock (the
// pull-in biases the fit), and the CUSUM threshold and the TCXO's untrained variance of
// config.hpp.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>

#include <vtr/gpsdo/capture.hpp>
#include <vtr/gpsdo/clock_ensemble.hpp>
#include <vtr/gpsdo/discipline.hpp>
#include <vtr/gpsdo/pps.hpp>
#include <vtr/gpsdo_hat/config.hpp>
#include <vtr/gpsdo_hat/pi_clock.hpp>
#include <vtr/servo/two_dac.hpp>

namespace vtr::gpsdo_hat {

// What one second gave.
struct second_report {
  std::int64_t second = 0; // seconds since the loop started, 1 at the first
  gpsdo::discipline_output loop{};
  servo::two_dac_codes codes{};
  gpsdo::phase_sample gnss{}; // local minus GNSS
  gpsdo::phase_sample tcxo{}; // local minus TCXO (invalid on the second it re-anchors)
  double applied = 0.0;       // the steering change the codes realized this second
  bool ocxo_pps = false;      // the OCXO PPS was measured, and there was a GNSS PPS before
  double ocxo_pps_offset = 0; // its time less the second's, counted as gnss.phase is, s
  gpsdo::ensemble_time ensemble{};
  bool ensemble_valid = false;
  double local_phase = 0.0; // the loop's estimate of the OCXO less GNSS time, s
  // The count of the Pi's clock when the second began, in ensemble time: whole cycles and
  // the fraction in 2^-32 of one (pi_clock.hpp).
  std::optional<gpsdo::ref_time> pi_count;

  // The OCXO less ensemble time, s: the ensemble's estimate once it runs, the loop's before.
  [[nodiscard]] double time_phase() const noexcept {
    return ensemble_valid ? ensemble.phase : local_phase;
  }
};

// Counters, for the host's status and the tests.
struct measurement_counters {
  std::uint64_t edges = 0;
  std::uint64_t refused = 0;       // converter results the coarse window refused
  std::uint64_t pps_used = 0;      // GNSS PPS samples the loop took
  std::uint64_t pps_refused = 0;   // GNSS PPS results refused by the capture path
  std::uint64_t pps_duplicate = 0; // a second PPS result in one second (the later kept)
};

// The read-back edges of a second for the outputs controller: their reference time.
struct readback {
  input in = input::ensemble_pps;
  gpsdo::ref_time time{};
};
inline constexpr std::size_t max_readbacks = 16;

class measurement {
public:
  explicit measurement(const firmware_config& c) noexcept
      : c_(c), conv_{gpsdo::tdc_converter(c.converter), gpsdo::tdc_converter(c.converter)},
        cal_{gpsdo::code_density<1024>(c.density), gpsdo::code_density<1024>(c.density)},
        pps_(pps_config(c)), tcxo_(tcxo_config(c)), disc_(loop_config(c)), act_(actuator_config(c)),
        ens_(ensemble_config(c)), pi_(pi_clock_config(c), c.pi_clock_hz) {}

  // The PIO count of reference index 0's edge, recorded when RSTIDX was released. Reference
  // time counts from the first one: after a later release the converters count from another
  // edge, and what lies between the two is added to what they say. Both are edges of the
  // reference, a whole number of periods apart (the coarse windows need the count exact to
  // a tick or two, so rounding cannot take the wrong one).
  void set_coarse_at_zero(std::int64_t coarse) noexcept {
    if (indexed_) {
      const auto k = static_cast<std::int64_t>(c_.converter.coarse_per_ref);
      const std::int64_t d = coarse - c_.converter.coarse_at_zero;
      index_zero_.period += (d + (d < 0 ? -k : k) / 2) / k;
    }
    indexed_ = true;
    c_.converter.coarse_at_zero = coarse;
    conv_ = {gpsdo::tdc_converter(c_.converter), gpsdo::tdc_converter(c_.converter)};
  }

  // One edge's converter result and the coarse window it was paired with.
  void edge(input in, gpsdo::tdc_raw raw, gpsdo::coarse_window w) noexcept {
    ++n_.edges;
    const unsigned t = channel_of(in).tdc - 1;
    if (in == input::tcxo || in == input::pi_clock)
      cal_[t].add(raw.stop); // uncorrelated with the reference: the code-density histogram
    const auto since_index = conv_[t].convert(raw, w, cal_[t]);
    if (!since_index) {
      ++n_.refused;
      if (in == input::gnss_pps)
        pps_failed_ = true;
      if (in == input::pi_clock) // later than a period of the clock after the arm
        pi_.doubt();
      return;
    }
    const gpsdo::ref_time time = *since_index + index_zero_;
    switch (in) {
    case input::gnss_pps:
      if (pps_seen_)
        ++n_.pps_duplicate;
      pps_time_ = time;
      pps_seen_ = true;
      break;
    case input::tcxo: {
      const gpsdo::input_phase ph = tcxo_.add(time);
      if (ph.valid) {
        if (ph.segment != tcxo_segment_) { // re-anchored: the phase is not continuous
          tcxo_segment_ = ph.segment;
          have_tcxo_ = false;
          reanchored_ = true;
        }
        tcxo_phase_ = ph.phase;
      }
      break;
    }
    case input::ocxo_pps:
      ocxo_pps_ = time;
      break;
    case input::ensemble_pps:
    case input::ensemble_10m:
      if (readbacks_ < max_readbacks)
        readback_[readbacks_++] = {in, time};
      break;
    case input::pi_clock:
      pi_.edge(time);
      break;
    case input::clk_out:
    case input::marker:
      break; // measured; nothing uses them yet
    }
  }

  // The delay of the PPS's path from now on, s (the antenna's cable is most of it). The
  // loop and the ensemble are told, so no receiver is blamed; the outputs follow as slowly
  // as the loop steers.
  void set_pps_delay(double seconds) noexcept {
    const double change = c_.pps_delay - seconds;
    c_.pps_delay = seconds;
    pps_.set_delay(seconds);
    disc_.zero_moved(change);
    ens_.zero_moved(change);
  }

  // The second's end: the receiver's qErr for the second's PPS (if it reported one) and
  // the OCXO's temperature (non-finite if unread).
  const second_report& end_second(std::optional<double> qerr, double ocxo_celsius) noexcept {
    ++second_;
    second_report& r = report_;
    r = {};
    r.second = second_;
    gpsdo::phase_sample s;
    if (pps_seen_) {
      s = pps_.add(*pps_time_, second_, qerr);
    } else if (pps_failed_) {
      ++n_.pps_refused;
    }
    if (second_ % c_.density_update_every == 0) {
      cal_[0].update();
      cal_[1].update();
    }
    // The ratio is learned only while the loop's own steering is quiet (warm-up, lock):
    // the fit subtracts the fine codes at the assumed fine gain, so while the loop pulls
    // in, the gain's error leaks the pull-in into the fit (the L8 finding).
    const gpsdo::mode m = out_.m;
    if (tcxo_phase_) {
      if (have_tcxo_ && (m == gpsdo::mode::warmup || m == gpsdo::mode::lock))
        act_.observe(*tcxo_phase_ - tcxo_last_);
      tcxo_last_ = *tcxo_phase_;
      have_tcxo_ = true;
    }
    // Late in the warm-up (the OCXO's decay nearly gone, the loop not yet steering), one
    // deliberate coarse step teaches the actuator its ratio from a clean record. It goes
    // the way the loop will steer (against the estimated frequency), so the fine DAC,
    // which compensates it, starts the acquisition with its span ahead of it.
    if (!calibrated_ && m == gpsdo::mode::warmup && second_ >= c_.ratio_calibration_after) {
      const servo::two_dac_config ac = actuator_config(c_);
      const double dc = -out_.frequency / (ac.fine_gain * ac.ratio);
      calibrated_ = act_.calibrate(dc > 0 ? static_cast<std::int64_t>(dc) + 1
                                          : static_cast<std::int64_t>(dc) - 1);
    }
    n_.pps_used += s.valid ? 1 : 0;
    out_ = disc_.update(s, ocxo_celsius);
    steer_ += out_.request;
    r.codes = act_.update(steer_, 1.0);
    const double now = act_.realized();
    disc_.applied(now - realized_);
    r.applied = now - realized_;
    realized_ = now;
    r.loop = out_;
    r.gnss = s;
    r.tcxo = {tcxo_phase_.has_value() && !reanchored_, second_, tcxo_phase_.value_or(0.0)};
    // The ensemble: the second's samples, then the steering it saw. It starts at the loop's
    // first lock: its model is the steady state's (the OCXO's noise, not its warm-up
    // decay of 2e-7, which the loop's inflated warm-up noise covers).
    ensemble_on_ = ensemble_on_ || out_.m == gpsdo::mode::lock;
    if (ensemble_on_) {
      ens_.update({r.gnss, r.tcxo});
      ens_.applied_local(r.applied);
    }
    r.ensemble = ens_.time();
    r.ensemble_valid = ensemble_on_ && ens_.status(0).started; // anchored to GNSS time
    // The loop's own estimate of the OCXO against GNSS, as the samples see it.
    r.local_phase = out_.phase - disc_.output_offset();
    if (const auto grid = pps_.grid(second_); ocxo_pps_ && grid) {
      // In [-0.5 s, 0.5 s): the PIO's divider started where it started, which is any place
      // in GNSS time's second.
      r.ocxo_pps = true;
      const auto hz = static_cast<std::int64_t>(c_.reference_hz);
      gpsdo::ref_time after = *ocxo_pps_ - *grid;
      after.period %= hz;
      const double at = after.periods() / static_cast<double>(hz);
      r.ocxo_pps_offset = at >= 0.5 ? at - 1.0 : (at < -0.5 ? at + 1.0 : at);
    }
    if (const auto now_at = second_begins(second_))
      r.pi_count = pi_.at(*now_at);
    if (const auto next = second_begins(second_ + 1))
      pi_.expect(*next);
    // The next second starts empty.
    pps_time_.reset();
    pps_seen_ = pps_failed_ = false;
    tcxo_phase_.reset();
    reanchored_ = false;
    ocxo_pps_.reset();
    ended_readbacks_ = readbacks_;
    readbacks_ = 0;
    return r;
  }

  // The read-back edges of the second that the last end_second ended (valid until the next
  // edge).
  [[nodiscard]] std::span<const readback> readbacks() const noexcept {
    return {readback_.data(), ended_readbacks_};
  }

  [[nodiscard]] const measurement_counters& counters() const noexcept { return n_; }
  [[nodiscard]] const gpsdo::discipline& loop() const noexcept { return disc_; }
  [[nodiscard]] const servo::two_dac_actuator<1>& actuator() const noexcept { return act_; }
  [[nodiscard]] const gpsdo::clock_ensemble<2>& ensemble() const noexcept { return ens_; }
  [[nodiscard]] const gpsdo::code_density<1024>& calibration(unsigned tdc) const noexcept {
    return cal_[tdc - 1];
  }
  [[nodiscard]] const firmware_config& config() const noexcept { return c_; }
  [[nodiscard]] const second_report& last() const noexcept { return report_; }

private:
  // When a second begins in ensemble time, as reference time. Nothing before the first PPS,
  // or while the estimate is no use.
  [[nodiscard]] std::optional<gpsdo::ref_time> second_begins(std::int64_t second) const noexcept {
    const auto grid = pps_.grid(second);
    const double phase = report_.time_phase();
    if (!grid || !(phase > -1.0 && phase < 1.0))
      return std::nullopt;
    const double periods = phase * static_cast<double>(c_.reference_hz);
    return *grid + gpsdo::ref_time::from_q32(static_cast<std::int64_t>(periods * 0x1p32));
  }

  firmware_config c_;
  std::array<gpsdo::tdc_converter, 2> conv_;
  std::array<gpsdo::code_density<1024>, 2> cal_;
  gpsdo::pps_phase<24> pps_;
  gpsdo::frequency_phase tcxo_;
  gpsdo::discipline disc_;
  servo::two_dac_actuator<1> act_;
  gpsdo::clock_ensemble<2> ens_;
  pi_clock_counter pi_;
  gpsdo::discipline_output out_{};
  measurement_counters n_{};
  second_report report_{};
  std::int64_t second_ = 0;
  bool indexed_ = false;         // the converters have an index 0
  gpsdo::ref_time index_zero_{}; // the present one, in reference time (the first is 0)
  double steer_ = 0.0;           // the total correction requested of the actuator
  double realized_ = 0.0;        // what its model says the codes give
  bool calibrated_ = false;
  bool ensemble_on_ = false;
  // The second in progress.
  std::optional<gpsdo::ref_time> pps_time_, ocxo_pps_;
  bool pps_seen_ = false, pps_failed_ = false;
  std::optional<double> tcxo_phase_;
  bool reanchored_ = false;
  bool have_tcxo_ = false;
  std::uint32_t tcxo_segment_ = 0;
  double tcxo_last_ = 0.0;
  std::array<readback, max_readbacks> readback_{};
  std::size_t readbacks_ = 0, ended_readbacks_ = 0;
};

} // namespace vtr::gpsdo_hat
