// An ensemble of N clocks measured against the local (steered) oscillator: one UD Kalman
// filter over every member's states, whose estimate of the local oscillator against true
// time is the ensemble time (the gpsdo-hat profile, plan/adhoc/gpsdo-hat.md item L4; the
// three-clock ensemble in ensemble.hpp is the standalone profile's fixed form).
//
// Every measurement is an input edge read on the local oscillator's timescale, minus its
// nominal time:
//   z_i = x_L - e_i
// with x_L the local oscillator's time error against true time and e_i the member's (its
// edge comes e_i early). A member declares what e_i is:
//   reference   e = b + c + v: a time source (GNSS PPS, an external PPS of a GNSS-
//               disciplined box) with white PM v, an offset b (calibrated: pinned at 0;
//               or estimated against the other references) and no clock state
//   oscillator  e = x + c + v: a free-running clock with its own phase, frequency and drift
//               x and power-law process noise q1..q3 (TCXO, the Pi's clock, an external
//               10 MHz); or, with same_clock = j, e = x_j + b + c + v: another output of
//               member j's clock (a box's PPS and its 10 MHz; the receiver's PPS clock and
//               CLK_OUT), with its own white PM and an offset b, not a second clock
//   derived     an output made from the local oscillator (the ensemble PPS read back):
//               compared with the value the caller expects (expect()), monitored, never
//               used to estimate
// c is the common error of a correlation group (group = g): one state shared by the
// group's members, first-order Gauss-Markov with stationary variance s^2 and epoch-to-
// epoch correlation phi (0: white, correlated measurement noise; near 1: a slow common
// wander such as the ionosphere seen by two co-located receivers). A box disciplined to
// GNSS is a reference in GNSS's group: its agreement with GNSS is not counted as
// independent evidence of time.
//
// State (S = 3 + 3N + G): [x_L, y_L, d_L], then three per member (phase, frequency, drift
// for an oscillator; offset b in the first for a reference or same-clock member; unused
// states are inert: never measured, never coupled), then one per group.
//
// Each epoch: predict, then each present member as a scalar update, references first,
// then oscillators, then same-clock members, then derived ones; each judged by its own
// source_monitor (outlier, step, noisy; quarantine and reacquire). A member's first
// sample sets its state; an oscillator absent for reinit_after epochs or more starts
// again from its next sample (its phase is arbitrary after a re-plug). The local
// oscillator's steering is applied with applied_local().
//
// Fault attribution generalizes ensemble.hpp's: a fault (outlier or step) in every
// present member, spanning at least two independent sources, is the local oscillator (it
// is in every measurement); faults confined to one source (a group, or a clock and its
// same-clock outputs) are that source; one faulted member is that member.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

#include <vtr/core/panic.hpp>
#include <vtr/estimation/clock_model.hpp>
#include <vtr/estimation/kalman.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/gpsdo/monitor.hpp>
#include <vtr/gpsdo/pps.hpp>

namespace vtr::gpsdo {

enum class member_role : std::uint8_t { reference, oscillator, derived };

struct member_config {
  member_role role = member_role::oscillator;
  double variance = 0.0;           // white PM private to this measurement, s^2 (> 0)
  estimation::clock_noise noise{}; // oscillator (own clock): q1, q2, q3 (r unused)
  int same_clock = -1;             // oscillator: observes member same_clock's clock
  int group = -1;                  // correlation group, or -1
  // Reference or same-clock member: the prior variance of its constant offset b (s^2);
  // 0 means calibrated (pinned at 0). bias_noise lets it wander (s^2 per second).
  double bias_variance = 0.0;
  double bias_noise = 0.0;
  // Oscillator (own clock): prior variances of frequency and drift at its first sample.
  double frequency_variance = 1e-10;
  double drift_variance = 1e-18;
};

struct group_config {
  double variance = 0.0;    // stationary variance of the common error, s^2
  double correlation = 0.0; // epoch-to-epoch correlation phi, 0 <= phi < 1
};

template <std::size_t N, std::size_t G = 0>
struct clock_ensemble_config {
  double tau = 1.0;                // epoch interval, s
  estimation::clock_noise local{}; // the local oscillator: q1, q2, q3
  double local_frequency_variance = 1e-12;
  double local_drift_variance = 1e-20;
  std::array<member_config, N> members{};
  std::array<group_config, G> groups{};
  monitor_config monitor{};
  std::uint32_t reinit_after = 600; // an oscillator absent this long restarts on return
};

// `either` is for ensemble_clock: two parted, and which of them is off cannot be told.
enum class blame : std::uint8_t { none, local, member, source, several, either };

struct attribution {
  blame kind = blame::none;
  int member = -1; // blame::member: the member; blame::source: its first faulted member
  int source = -1; // blame::source: source_of(member)
};

struct member_status {
  bool present = false; // a valid sample this epoch
  bool used = false;    // it updated the filter this epoch
  bool started = false; // its state has been set from a sample
  fault kind = fault::none;
  source_state state = source_state::healthy;
  double residual = 0.0;            // innovation this epoch, s
  double innovation_variance = 0.0; // its predicted variance, s^2
  // This epoch's weight: the change of the ensemble phase per second of change in z (the
  // Kalman gain on x_L), 0 when not used.
  double gain = 0.0;
  std::uint64_t absent = 0; // consecutive epochs without a sample
};

struct ensemble_time {
  // The local oscillator against ensemble time: local time minus phase is ensemble time.
  double phase = 0.0, frequency = 0.0, drift = 0.0;
  linalg::matrix<3, 3> covariance{};
};

struct member_estimate {
  // Oscillator (own clock): its phase, frequency and drift against ensemble time.
  // Reference or same-clock member: offset is b.
  double phase = 0.0, frequency = 0.0, drift = 0.0, offset = 0.0;
  double phase_variance = 0.0, frequency_variance = 0.0, offset_variance = 0.0;
};

struct ensemble_epoch {
  attribution fault;
  std::size_t used = 0; // members that updated the filter
};

template <std::size_t N, std::size_t G = 0>
class clock_ensemble {
public:
  static constexpr std::size_t states = 3 + 3 * N + G;
  using config = clock_ensemble_config<N, G>;
  using vec = linalg::vector<states>;
  using mat = linalg::matrix<states, states>;

  // A calibrated offset's variance: known to far below any measurement noise.
  static constexpr double pinned = 1e-30;

  // The declarations are consistent: indices in range, a same-clock member names an
  // oscillator with its own clock, every variance positive, 0 <= phi < 1, monitor valid.
  [[nodiscard]] static constexpr bool valid(const config& c) noexcept;

  explicit clock_ensemble(const config& c) noexcept;

  // One epoch: z[i] is member i's sample (absent when invalid or not finite). Members whose
  // role is derived are compared with their expect() value.
  ensemble_epoch update(const std::array<phase_sample, N>& z) noexcept;

  // The value a derived member's next sample should have (the trim commanded), s.
  void expect(std::size_t i, double value) noexcept { expected_[i] = value; }
  // Known steering of the local oscillator: its frequency changed by `change`.
  void applied_local(double change) noexcept;
  // From now on every reference's samples are `change` seconds more than they would have
  // been (a delay in their path was corrected). The clocks go on as they were; only what
  // is called zero moved, and no member is blamed for it.
  void zero_moved(double change) noexcept;
  // From now on a member's samples have this variance (s^2) and this bias_allowance (s). A
  // member that starts again has the configuration's allowance until the next call.
  void expect_noise(std::size_t which, double variance, double bias_allowance) noexcept;
  // The member's next sample is its first one: its past faults are forgotten.
  void watch_again(std::size_t which) noexcept { st_[which].started = false; }

  [[nodiscard]] ensemble_time time() const noexcept;
  [[nodiscard]] member_estimate member(std::size_t i) const noexcept;
  [[nodiscard]] const member_status& status(std::size_t i) const noexcept { return st_[i]; }
  [[nodiscard]] const estimation::ud_kalman<states>& filter() const noexcept { return kf_; }
  [[nodiscard]] const config& configuration() const noexcept { return c_; }

  // Members with the same source fail together: a group, or a clock and its same-clock
  // outputs. Independent members have distinct sources.
  [[nodiscard]] int source_of(std::size_t i) const noexcept;

private:
  static constexpr std::size_t block(std::size_t i) noexcept { return 3 + 3 * i; }
  static constexpr std::size_t group_state(std::size_t g) noexcept { return 3 + 3 * N + g; }
  [[nodiscard]] constexpr bool own_clock(std::size_t i) const noexcept;
  [[nodiscard]] constexpr bool has_offset(std::size_t i) const noexcept;
  [[nodiscard]] int pass_of(std::size_t i) const noexcept;
  // The state index of the clock member i observes (an oscillator's own, or its owner's).
  [[nodiscard]] std::size_t clock_state(std::size_t i) const noexcept;

  [[nodiscard]] vec row(std::size_t i) const noexcept;

  void predict() noexcept;
  void put_clock(mat& f, mat& q, std::size_t at, const estimation::clock_noise& n) const noexcept;

  void process(std::size_t i, double z) noexcept;

  // The member's first sample (or its first after a long absence) sets its state so that
  // its residual is zero; false when it cannot be set yet.
  bool start(std::size_t i, double z) noexcept;

  // A quarantined member settled at a new offset (and rate): re-align what moved.
  void reacquire(std::size_t i, const verdict& v) noexcept;
  [[nodiscard]] bool other_reference_healthy(std::size_t i) const noexcept;
  // Resets the states with a nonzero prior: their mean to 0, their covariance to the
  // prior, uncorrelated with the rest (a transition that forgets them, in UD form).
  void restart(const std::array<double, states>& prior) noexcept;

  // The Kalman gain on x_L for measurement row h with innovation variance s: (P h)_0 / s,
  // from U D U^T without forming P.
  [[nodiscard]] double gain(const vec& h, double s) const noexcept;
  [[nodiscard]] double cov(std::size_t i, std::size_t j) const noexcept;

  [[nodiscard]] attribution attribute() const noexcept;

  config c_;
  estimation::ud_kalman<states> kf_;
  std::array<source_monitor, N> mon_;
  std::array<member_status, N> st_{};
  std::array<double, N> expected_{};
  bool time_started_ = false;
};

} // namespace vtr::gpsdo

#include <vtr/gpsdo/detail/clock_ensemble_impl.hpp> // IWYU pragma: export
