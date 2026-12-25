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

enum class blame : std::uint8_t { none, local, member, source, several };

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
  [[nodiscard]] static constexpr bool valid(const config& c) noexcept {
    if (!(c.tau > 0) || !source_monitor::valid(c.monitor))
      return false;
    for (std::size_t i = 0; i < N; ++i) {
      const member_config& m = c.members[i];
      if (!(m.variance > 0) || m.bias_variance < 0 || m.bias_noise < 0)
        return false;
      if (m.group >= static_cast<int>(G) || m.group < -1)
        return false;
      if (m.same_clock != -1) {
        if (m.same_clock < 0 || m.same_clock >= static_cast<int>(N) ||
            m.same_clock == static_cast<int>(i) || m.role != member_role::oscillator)
          return false;
        const member_config& o = c.members[static_cast<std::size_t>(m.same_clock)];
        if (o.role != member_role::oscillator || o.same_clock != -1)
          return false;
      }
      if (m.role == member_role::derived && m.group != -1)
        return false;
    }
    for (const group_config& g : c.groups)
      if (!(g.variance > 0) || g.correlation < 0 || !(g.correlation < 1))
        return false;
    return true;
  }

  explicit clock_ensemble(const config& c) noexcept : c_(c) {
    VTR_ASSERT(valid(c));
    for (auto& m : mon_)
      m = source_monitor(c.monitor);
    std::array<double, states> p0{};
    p0[0] = 1e-6;
    p0[1] = c.local_frequency_variance;
    p0[2] = c.local_drift_variance;
    for (std::size_t i = 0; i < N; ++i) {
      const std::size_t b = block(i);
      p0[b] = p0[b + 1] = p0[b + 2] = 1.0; // inert unless used below
      const member_config& m = c.members[i];
      if (own_clock(i)) {
        p0[b] = 1e-6;
        p0[b + 1] = m.frequency_variance;
        p0[b + 2] = m.drift_variance;
      } else if (has_offset(i)) {
        p0[b] = m.bias_variance > 0 ? m.bias_variance : pinned;
      }
    }
    for (std::size_t g = 0; g < G; ++g)
      p0[group_state(g)] = c.groups[g].variance;
    kf_.init(vec{}, mat::diagonal(p0));
  }

  // One epoch: z[i] is member i's sample (absent when invalid or not finite). Members whose
  // role is derived are compared with their expect() value.
  ensemble_epoch update(const std::array<phase_sample, N>& z) noexcept {
    predict();
    for (std::size_t i = 0; i < N; ++i) {
      member_status& s = st_[i];
      s.absent = s.present ? 0 : s.absent; // last epoch's presence ended a gap
      s.present = z[i].usable();
      s.used = false;
      s.kind = fault::none;
      s.residual = s.innovation_variance = s.gain = 0.0;
      if (!s.present)
        ++s.absent;
    }
    ensemble_epoch out;
    constexpr int passes = 4;
    for (int pass = 0; pass < passes; ++pass)
      for (std::size_t i = 0; i < N; ++i)
        if (st_[i].present && pass_of(i) == pass)
          process(i, z[i].phase);
    for (const member_status& s : st_)
      out.used += s.used ? 1 : 0;
    out.fault = attribute();
    return out;
  }

  // The value a derived member's next sample should have (the trim commanded), s.
  void expect(std::size_t i, double value) noexcept { expected_[i] = value; }
  // Known steering of the local oscillator: its frequency changed by `change`.
  void applied_local(double change) noexcept {
    vec d{};
    d[1] = change;
    kf_.shift(d);
  }

  [[nodiscard]] ensemble_time time() const noexcept {
    ensemble_time t;
    const vec& x = kf_.state();
    t.phase = x[0];
    t.frequency = x[1];
    t.drift = x[2];
    for (std::size_t i = 0; i < 3; ++i)
      for (std::size_t j = 0; j < 3; ++j)
        t.covariance(i, j) = cov(i, j);
    return t;
  }
  [[nodiscard]] member_estimate member(std::size_t i) const noexcept {
    member_estimate e;
    const vec& x = kf_.state();
    const std::size_t b = block(i);
    if (own_clock(i)) {
      e.phase = x[b];
      e.frequency = x[b + 1];
      e.drift = x[b + 2];
      e.phase_variance = kf_.variance(b);
      e.frequency_variance = kf_.variance(b + 1);
    } else if (has_offset(i)) {
      e.offset = x[b];
      e.offset_variance = kf_.variance(b);
    }
    return e;
  }
  [[nodiscard]] const member_status& status(std::size_t i) const noexcept { return st_[i]; }
  [[nodiscard]] const estimation::ud_kalman<states>& filter() const noexcept { return kf_; }
  [[nodiscard]] const config& configuration() const noexcept { return c_; }

  // Members with the same source fail together: a group, or a clock and its same-clock
  // outputs. Independent members have distinct sources.
  [[nodiscard]] int source_of(std::size_t i) const noexcept {
    const member_config& m = c_.members[i];
    if (m.same_clock >= 0)
      return source_of(static_cast<std::size_t>(m.same_clock));
    if (m.group >= 0)
      return static_cast<int>(N) + m.group;
    return static_cast<int>(i);
  }

private:
  static constexpr std::size_t block(std::size_t i) noexcept { return 3 + 3 * i; }
  static constexpr std::size_t group_state(std::size_t g) noexcept { return 3 + 3 * N + g; }
  [[nodiscard]] constexpr bool own_clock(std::size_t i) const noexcept {
    return c_.members[i].role == member_role::oscillator && c_.members[i].same_clock < 0;
  }
  [[nodiscard]] constexpr bool has_offset(std::size_t i) const noexcept {
    const member_config& m = c_.members[i];
    return m.role == member_role::reference ||
           (m.role == member_role::oscillator && m.same_clock >= 0);
  }
  [[nodiscard]] int pass_of(std::size_t i) const noexcept {
    const member_config& m = c_.members[i];
    if (m.role == member_role::reference)
      return 0;
    if (m.role == member_role::derived)
      return 3;
    return m.same_clock < 0 ? 1 : 2;
  }
  // The state index of the clock member i observes (an oscillator's own, or its owner's).
  [[nodiscard]] std::size_t clock_state(std::size_t i) const noexcept {
    const int o = c_.members[i].same_clock;
    return block(o >= 0 ? static_cast<std::size_t>(o) : i);
  }

  [[nodiscard]] vec row(std::size_t i) const noexcept {
    vec h{};
    const member_config& m = c_.members[i];
    h[0] = 1;
    if (m.role == member_role::oscillator)
      h[clock_state(i)] = -1;
    if (has_offset(i))
      h[block(i)] = -1;
    if constexpr (G > 0)
      if (m.group >= 0)
        h[group_state(static_cast<std::size_t>(m.group))] = -1;
    return h;
  }

  void predict() noexcept {
    mat f = mat::identity(), q{};
    put_clock(f, q, 0, c_.local);
    for (std::size_t i = 0; i < N; ++i) {
      if (own_clock(i))
        put_clock(f, q, block(i), c_.members[i].noise);
      else if (has_offset(i))
        q(block(i), block(i)) = c_.members[i].bias_noise * c_.tau;
    }
    for (std::size_t g = 0; g < G; ++g) {
      const group_config& gc = c_.groups[g];
      const std::size_t k = group_state(g);
      f(k, k) = gc.correlation;
      q(k, k) = gc.variance * (1 - gc.correlation * gc.correlation);
    }
    kf_.predict(f, q);
  }
  void put_clock(mat& f, mat& q, std::size_t at, const estimation::clock_noise& n) const noexcept {
    const auto f3 = estimation::clock_transition(c_.tau);
    const auto q3 = estimation::clock_process_noise(n, c_.tau);
    for (std::size_t i = 0; i < 3; ++i)
      for (std::size_t j = 0; j < 3; ++j) {
        f(at + i, at + j) = f3(i, j);
        q(at + i, at + j) = q3(i, j);
      }
  }

  void process(std::size_t i, double z) noexcept {
    member_status& s = st_[i];
    const member_config& m = c_.members[i];
    if (m.role == member_role::derived) {
      const verdict v = mon_[i].assess({z - expected_[i], m.variance});
      s.residual = z - expected_[i];
      s.innovation_variance = m.variance;
      s.kind = v.kind;
      s.state = v.state;
      if (v.reacquire)
        mon_[i].accept(); // the output settled at a new offset: watched from there
      s.started = true;
      return;
    }
    if (!s.started || (own_clock(i) && s.absent >= c_.reinit_after)) {
      if (!start(i, z))
        return; // a same-clock member waits for its clock
    }
    const vec h = row(i);
    const auto inn = kf_.preview(h, z, m.variance);
    s.residual = inn.residual;
    s.innovation_variance = inn.variance;
    const verdict v = mon_[i].assess(inn);
    s.kind = v.kind;
    s.state = v.state;
    if (v.reacquire) {
      reacquire(i, v);
      mon_[i].accept();
      s.state = mon_[i].state();
    } else if (v.use) {
      s.gain = gain(h, inn.variance);
      kf_.update(h, z, m.variance);
      s.used = true;
    }
  }

  // The member's first sample (or its first after a long absence) sets its state so that
  // its residual is zero; false when it cannot be set yet.
  bool start(std::size_t i, double z) noexcept {
    const member_config& m = c_.members[i];
    vec x = kf_.state();
    // With no groups the branch is not compiled: GCC's -Warray-bounds (-Os, Cortex-M)
    // otherwise sees an index past the state for a group that cannot exist.
    double common = 0.0;
    if constexpr (G > 0)
      if (m.group >= 0)
        common = x[group_state(static_cast<std::size_t>(m.group))];
    const std::size_t b = block(i);
    if (m.role == member_role::reference) {
      if (!time_started_) {
        // The first time reference sets time: the local oscillator and every clock
        // already started move together (their differences were measured).
        const double delta = z + x[b] + common - x[0];
        x[0] += delta;
        for (std::size_t j = 0; j < N; ++j)
          if (own_clock(j) && st_[j].started)
            x[block(j)] += delta;
        time_started_ = true;
      } else if (m.bias_variance > 0) {
        x[b] = x[0] - z - common;
      }
      kf_.set_state(x);
    } else if (own_clock(i)) {
      std::array<double, states> prior{};
      prior[b] = 1e-6;
      prior[b + 1] = m.frequency_variance;
      prior[b + 2] = m.drift_variance;
      restart(prior);
      x = kf_.state();
      x[b] = x[0] - z - common;
      x[b + 1] = x[1]; // nominal: the local oscillator's rate until measured
      x[b + 2] = 0;
      kf_.set_state(x);
    } else { // same-clock
      const std::size_t o = static_cast<std::size_t>(m.same_clock);
      if (!st_[o].started)
        return false;
      if (m.bias_variance > 0) {
        std::array<double, states> prior{};
        prior[b] = m.bias_variance;
        restart(prior);
        x = kf_.state();
        x[b] = x[0] - x[block(o)] - z - common;
        kf_.set_state(x);
      }
    }
    mon_[i] = source_monitor(c_.monitor);
    st_[i].started = true;
    st_[i].state = source_state::healthy;
    return true;
  }

  // A quarantined member settled at a new offset (and rate): re-align what moved.
  void reacquire(std::size_t i, const verdict& v) noexcept {
    const member_config& m = c_.members[i];
    const double dy = v.rate / c_.tau;
    // The new offset is known no better than the member's predicted variance, which holds
    // the uncertainty of what it is read against as well as its own noise: a 10 MHz
    // re-aligned against a box phase its PPS just set must stay free to follow the PPS's
    // later correction, or the two disagree for good and the PPS is quarantined again.
    const double reopen = 4 * std::max(m.variance, st_[i].innovation_variance);
    vec delta{};
    std::array<double, states> open{};
    if (m.role == member_role::reference && !other_reference_healthy(i)) {
      // The only trusted time reference moved: every clock is measured against it, so all
      // re-align (as ensemble.hpp and discipline do), and their uncertainty re-opens.
      delta[0] = v.offset;
      delta[1] = dy;
      open[0] = reopen;
      open[1] = 1e-18;
      for (std::size_t j = 0; j < N; ++j)
        if (own_clock(j) && st_[j].started) {
          delta[block(j)] = v.offset;
          delta[block(j) + 1] = dy;
          open[block(j)] = reopen;
          open[block(j) + 1] = 1e-18;
        }
    } else if (own_clock(i)) {
      delta[block(i)] = -v.offset; // z = x_L - x_i
      delta[block(i) + 1] = -dy;
      open[block(i)] = reopen;
      open[block(i) + 1] = 1e-18;
    } else {
      // A reference among healthy ones, or a same-clock output: its own offset moved.
      delta[block(i)] = -v.offset;
      open[block(i)] = reopen;
    }
    kf_.predict(mat::identity(), mat::diagonal(open)); // P + diag(open), in UD form
    kf_.shift(delta);
    // A quarantined member whose prediction this moved was watched against the old one:
    // its window would mix residuals from before and after the shift and offer a wrong
    // offset, so its watch starts again.
    // (A time shift moves the local oscillator and every clock together: the oscillators'
    // predictions, differences of the two, do not move.)
    for (std::size_t j = 0; j < N; ++j)
      if (j != i && c_.members[j].role != member_role::derived && linalg::dot(row(j), delta) != 0.0)
        mon_[j].rewatch();
  }
  [[nodiscard]] bool other_reference_healthy(std::size_t i) const noexcept {
    for (std::size_t j = 0; j < N; ++j)
      if (j != i && c_.members[j].role == member_role::reference && source_of(j) != source_of(i) &&
          st_[j].present && st_[j].started && mon_[j].state() == source_state::healthy)
        return true;
    return false;
  }
  // Resets the states with a nonzero prior: their mean to 0, their covariance to the
  // prior, uncorrelated with the rest (a transition that forgets them, in UD form).
  void restart(const std::array<double, states>& prior) noexcept {
    mat f = mat::identity();
    for (std::size_t k = 0; k < states; ++k)
      if (prior[k] > 0)
        f(k, k) = 0;
    kf_.predict(f, mat::diagonal(prior));
  }

  // The Kalman gain on x_L for measurement row h with innovation variance s: (P h)_0 / s,
  // from U D U^T without forming P.
  [[nodiscard]] double gain(const vec& h, double s) const noexcept {
    const auto& u = kf_.u();
    const auto& d = kf_.d();
    double ph0 = 0;
    for (std::size_t k = 0; k < states; ++k) {
      double fk = 0;
      for (std::size_t j = 0; j <= k; ++j)
        fk += u(j, k) * h[j];
      ph0 += u(0, k) * d[k] * fk;
    }
    return s > 0 ? ph0 / s : 0.0;
  }
  [[nodiscard]] double cov(std::size_t i, std::size_t j) const noexcept {
    const auto& u = kf_.u();
    const auto& d = kf_.d();
    double s = 0;
    for (std::size_t k = (i > j ? i : j); k < states; ++k)
      s += u(i, k) * d[k] * u(j, k);
    return s;
  }

  [[nodiscard]] attribution attribute() const noexcept {
    attribution a;
    std::size_t present = 0, faulted = 0;
    int first = -1, first_source = -1;
    bool one_source = true, several_sources_present = false;
    int some_source = -1;
    for (std::size_t i = 0; i < N; ++i) {
      const member_status& s = st_[i];
      if (!s.present || !s.started)
        continue;
      const bool bad = s.kind == fault::outlier || s.kind == fault::step;
      const int src = source_of(i);
      if (c_.members[i].role != member_role::derived) {
        ++present;
        if (some_source < 0)
          some_source = src;
        else if (src != some_source)
          several_sources_present = true;
      }
      if (!bad)
        continue;
      ++faulted;
      if (first < 0) {
        first = static_cast<int>(i);
        first_source = src;
      } else if (src != first_source) {
        one_source = false;
      }
    }
    if (faulted == 0)
      return a;
    // Every present (non-derived) member faulted, across independent sources: the local
    // oscillator, common to every measurement.
    std::size_t faulted_measuring = 0;
    for (std::size_t i = 0; i < N; ++i) {
      const member_status& s = st_[i];
      if (s.present && s.started && c_.members[i].role != member_role::derived &&
          (s.kind == fault::outlier || s.kind == fault::step))
        ++faulted_measuring;
    }
    if (present >= 2 && faulted_measuring == present && several_sources_present) {
      a.kind = blame::local;
      return a;
    }
    a.member = first;
    if (faulted == 1) {
      a.kind = blame::member;
    } else if (one_source) {
      a.kind = blame::source;
      a.source = first_source;
    } else {
      a.kind = blame::several;
    }
    return a;
  }

  config c_;
  estimation::ud_kalman<states> kf_;
  std::array<source_monitor, N> mon_;
  std::array<member_status, N> st_{};
  std::array<double, N> expected_{};
  bool time_started_ = false;
};

} // namespace vtr::gpsdo
