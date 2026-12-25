// The simulated twin of the GPSDO's physics: oscillators, a GNSS receiver's PPS and the
// capture counters, deterministic for a seed (decision 0032; design/hardware/gpsdo.md).
//
//   normal_source     seeded standard normal deviates (splitmix64, Marsaglia polar)
//   flicker           approximately 1/f noise from a sum of first-order relaxation
//                     processes, two poles per decade between two corner times (within
//                     about +/- 1 dB of 1/f between them; bounded memory, streaming)
//   oscillator        phase and fractional frequency of a crystal oscillator: white,
//                     random-walk and random-run FM discretized exactly (the
//                     Zucca-Tavella covariance, so a Kalman filter can be given the true
//                     model), flicker FM, linear drift, an exponential warm-up, a
//                     quadratic temperature coefficient, and a quadratic EFC curve driven
//                     by a DAC code
//   gnss_receiver     the PPS edges a receiver emits for each second of GNSS time: the
//                     true edge plus receiver noise, a cable and receiver delay bias, a
//                     diurnal ionospheric wander, quantized to the receiver's own clock
//                     period (the sawtooth; a receiver clock whose phase advances by a
//                     multiple of the period per second gives the "hanging bridge"), the
//                     qErr it reports for that edge (when it has one), and outages
//   capture_count     the reading of a free-running counter clocked by an oscillator at
//                     a nominal frequency, at a given true time
//
// An oscillator is made from a kind by its name (quartz.hpp) and is asked in units with a
// direction: `oscillator clock(quartz::ocxo, 1); clock.step(s(1), {.steered = rate});
// clock.offset().ahead()`. bench.hpp puts it on a board. The calls that take bare numbers
// have seconds for phase and time and dimensionless fractional frequency. Simulation time t
// is GNSS (true) time in seconds since the start.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>

#include <vtr/clocksim/quartz.hpp> // IWYU pragma: export
#include <vtr/core/panic.hpp>
#include <vtr/estimation/clock_model.hpp>
#include <vtr/estimation/kalman.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/linalg/linalg.hpp>
#include <vtr/timebase/units.hpp>

namespace vtr::clocksim {

class normal_source {
public:
  constexpr explicit normal_source(std::uint64_t seed) noexcept : s_(seed) {}
  constexpr std::uint64_t bits() noexcept {
    std::uint64_t z = (s_ += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
  constexpr double uniform() noexcept { return static_cast<double>(bits() >> 11) * 0x1p-53; }
  constexpr double normal() noexcept {
    if (has_spare_) {
      has_spare_ = false;
      return spare_;
    }
    for (;;) {
      const double u = 2 * uniform() - 1, v = 2 * uniform() - 1;
      const double q = u * u + v * v;
      if (q > 0 && q < 1) {
        const double m = fmath::sqrt(-2 * fmath::log(q) / q);
        spare_ = v * m;
        has_spare_ = true;
        return u * m;
      }
    }
  }

private:
  std::uint64_t s_;
  double spare_ = 0.0;
  bool has_spare_ = false;
};

// Approximately 1/f: K first-order processes with time constants spaced a half decade
// apart from tau_min (K = 16 spans 7.5 decades), each with the same stationary variance,
// so the sum has equal power per decade. step(dt) returns the next value; its Allan
// deviation (as a frequency) is flat at about `level`. (One pole per decade ripples
// enough to read as a steeper slope: the lag-1 noise identifier then called it random
// walk; half-decade spacing reads as flicker.)
template <std::size_t K = 16>
class flicker {
public:
  constexpr flicker(double level, double tau_min) noexcept : level_(level), tau_min_(tau_min) {}
  constexpr double step(double dt, normal_source& rng) noexcept {
    double sum = 0.0;
    double tau = tau_min_;
    for (std::size_t k = 0; k < K; ++k) {
      const double a = fmath::exp(-dt / tau);
      // Stationary variance s^2 per pole. The constant makes the flicker FM Allan
      // deviation about `level` (two poles per decade share what one had).
      const double s = level_ * 0.35355339059327376;
      state_[k] = a * state_[k] + s * fmath::sqrt(1 - a * a) * rng.normal();
      sum += state_[k];
      tau *= 3.1622776601683795;
    }
    return sum;
  }

private:
  double level_;
  double tau_min_;
  double state_[K]{};
};

// What an oscillator goes through for a while.
struct conditions {
  timebase::rate steered{};              // what your program does to its rate
  double celsius = 25.0;                 // the temperature
  std::optional<std::int64_t> code = {}; // the DAC's setting; the middle of its range if none
};

class oscillator {
public:
  constexpr oscillator(const oscillator_params& p, std::uint64_t seed) noexcept
      : p_(p), rng_(seed), flicker_(p.flicker_fm, 1.0) {
    state_[1] = p.y0;
    state_[2] = p.drift;
  }
  // One of a kind (quartz.hpp). Another seed is another one out of the same box, which runs
  // at a rate of its own. A template, so that `oscillator({.noise = ...}, 1)` is no question
  // of which of the two is meant.
  template <std::same_as<quartz> Kind>
  constexpr oscillator(const Kind& kind, std::uint64_t seed) noexcept
      : oscillator(kind.picked_by(normal_source(~seed).normal()), seed) {}

  // Advances by `time`, a step of any length, for all of which the conditions hold. A
  // negative time, or one that is no number, stops the program.
  constexpr void step(timebase::fine_duration time, const conditions& during = {}) noexcept {
    VTR_ASSERT(time.finite() && time.seconds() >= 0 && during.steered.finite());
    if (time.seconds() == 0)
      return;
    const double middle = 0.5 * static_cast<double>(p_.code_min + p_.code_max);
    step(time.seconds(), during.celsius, during.code ? static_cast<double>(*during.code) : middle,
         during.steered.fast().fraction());
  }
  // The same for a long time, in steps of a minute, in which the oscillator can warm up.
  constexpr void run(timebase::fine_duration time, const conditions& during = {}) noexcept {
    constexpr auto minute = timebase::s(60);
    for (; time > minute; time = time - minute)
      step(minute, during);
    step(time, during);
  }

  // How far its clock is from true time, and how fast it runs now. No real clock tells.
  [[nodiscard]] constexpr timebase::offset offset() const noexcept {
    return timebase::ahead(timebase::s(phase()));
  }
  [[nodiscard]] constexpr timebase::rate runs() const noexcept {
    return timebase::fast(timebase::parts::from_fraction(frequency()));
  }

  // Advances by dt seconds at temperature temp with the DAC at code (the code's effect
  // is applied over the whole step), plus y_external: a fractional frequency held over the
  // step from outside the model (an EFC chain computed by the caller, hat.hpp).
  constexpr void step(double dt, double temp = 25.0, double code = 0.0,
                      double y_external = 0.0) noexcept {
    // The stochastic part: exact discretization of the three Wiener processes.
    const auto f = estimation::clock_transition(dt);
    const auto q = estimation::clock_process_noise(p_.noise, dt);
    // Q = U D U^T (semidefinite: q3 = 0 or q2 = 0 leave zero directions); w = U sqrt(D) z.
    const auto qf = estimation::detail::ud_psd(q);
    linalg::vector<3> z;
    for (std::size_t i = 0; i < 3; ++i)
      z[i] = fmath::sqrt(qf.d[i]) * rng_.normal();
    const linalg::vector<3> w = qf.u * z;
    // Deterministic frequency terms over this step (held constant across it).
    const double warm = p_.warmup_amplitude * fmath::exp(-t_ / p_.warmup_time);
    const double dtemp = temp - p_.temp_ref;
    const double u = normalized(code);
    const double extra = warm + p_.temp_coeff * dtemp + p_.temp_coeff2 * dtemp * dtemp + p_.efc0 +
                         p_.efc1 * u + p_.efc2 * u * u + y_external +
                         (p_.flicker_fm > 0 ? flicker_.step(dt, rng_) : 0.0);
    state_ = f * state_ + w;
    state_[0] += extra * dt;
    last_extra_ = extra;
    t_ += dt;
  }

  // A sudden, permanent change of the frequency by dy (a fault: a crystal's frequency jump).
  constexpr void jump_frequency(double dy) noexcept { state_[1] += dy; }

  // Accumulated phase (time error of this oscillator's clock vs true time), s.
  [[nodiscard]] constexpr double phase() const noexcept { return state_[0]; }
  // Its fractional frequency now (the stochastic part plus the deterministic terms).
  [[nodiscard]] constexpr double frequency() const noexcept { return state_[1] + last_extra_; }
  [[nodiscard]] constexpr double time() const noexcept { return t_; }
  [[nodiscard]] constexpr double normalized(double code) const noexcept {
    const double mid = 0.5 * static_cast<double>(p_.code_min + p_.code_max);
    const double half = 0.5 * static_cast<double>(p_.code_max - p_.code_min);
    return half > 0 ? (code - mid) / half : 0.0;
  }
  // The true EFC curve (for tests).
  [[nodiscard]] constexpr double efc_frequency(double code) const noexcept {
    const double u = normalized(code);
    return p_.efc0 + p_.efc1 * u + p_.efc2 * u * u;
  }

private:
  oscillator_params p_;
  normal_source rng_;
  flicker<16> flicker_;
  linalg::vector<3> state_{};
  double last_extra_ = 0.0;
  double t_ = 0.0;
};

struct receiver_params {
  double clock_period = 8e-9;  // the receiver's PPS quantization (125 MHz)
  double clock_y = 1.3e-7;     // its clock's fractional frequency offset (sawtooth beat)
  double clock_drift = 0.0;    // 1/s
  double noise = 2e-9;         // white PPS noise after qErr, s
  double bias = 0.0;           // antenna cable and receiver delay, s
  double iono_amplitude = 0.0; // diurnal wander (single-band), s
  double iono_period = 86400.0;
  double qerr_noise = 3e-10; // error of the reported qErr, s
  bool reports_qerr = true;
  // An error that lasts from pulse to pulse, as satellites and their reflections make: its
  // standard deviation, and how long it takes to become another one, s.
  double lasting = 0.0;
  double lasting_over = 100.0;
};

// The receiver has no pulse for a while, once or again and again.
struct outage {
  timebase::fine_duration from{}, lasting{};
  timebase::fine_duration every{}; // from the start of one to the next; once, if left out
};

// From some second on every pulse comes later, or sooner if negative.
struct pulse_jump {
  timebase::fine_duration from{}, later_by{};
};

struct pps_edge {
  double error = 0.0; // emitted edge minus true GNSS second, s
  double qerr = 0.0;  // what the receiver reports for it (0 when it reports none)
  bool valid = true;  // false during an outage (no edge)
};

class gnss_receiver {
public:
  constexpr gnss_receiver(const receiver_params& p, std::uint64_t seed) noexcept
      : p_(p), rng_(seed), clock_phase_(0.37 * p.clock_period) {}

  // The PPS for GNSS second k (call for k = 0, 1, 2, ... in order).
  constexpr pps_edge pps(std::int64_t k) noexcept {
    const double t = static_cast<double>(k);
    // The receiver's own clock ticks at offsets clock_phase_ + n T from true time; its
    // phase moves by its frequency offset each second.
    const double y = p_.clock_y + p_.clock_drift * t;
    clock_phase_ = fmod_positive(clock_phase_ + y, p_.clock_period);
    const double iono = p_.iono_amplitude * sinusoid(2 * fmath::pi * t / p_.iono_period);
    if (p_.lasting > 0) {
      const double kept = k_started_ ? fmath::exp(-1.0 / p_.lasting_over) : 0.0;
      lasting_ = kept * lasting_ + p_.lasting * fmath::sqrt(1 - kept * kept) * rng_.normal();
      k_started_ = true;
    }
    const double ideal = p_.bias + jump_at(k) + iono + lasting_ + p_.noise * rng_.normal();
    // The edge comes out on the first receiver tick at or after the ideal instant.
    const double ticks = ceil_positive((ideal - clock_phase_) / p_.clock_period);
    const double edge = clock_phase_ + ticks * p_.clock_period;
    pps_edge e;
    e.error = edge;
    e.qerr = p_.reports_qerr ? (ideal - edge) + p_.qerr_noise * rng_.normal() : 0.0;
    e.valid = !in_outage(k);
    return e;
  }
  // Outages: no edges for k in [from, to). At most 8; returns whether it was kept, and the
  // compiler insists on a look: a test whose outage never came passes for nothing.
  [[nodiscard]] constexpr bool add_outage(std::int64_t from, std::int64_t to) noexcept {
    return keep_outage({from, to - from, 0});
  }
  // The same in times, rounded to whole seconds. Refused also when it lasts no time, or not
  // less than the time from one to the next.
  [[nodiscard]] constexpr bool add_outage(const outage& gone) noexcept {
    if (!gone.from.finite() || !gone.lasting.finite() || !gone.every.finite())
      return false;
    const span kept{whole(gone.from), whole(gone.lasting), whole(gone.every)};
    if (kept.lasting <= 0 || kept.every < 0 || (kept.every > 0 && kept.every <= kept.lasting))
      return false;
    return keep_outage(kept);
  }
  // A time jump: from second k on, every edge comes `size` seconds later (a receiver that
  // re-solves its time or changes its delay; the qErr still describes its own grid). At
  // most 8; returns whether it was kept.
  [[nodiscard]] constexpr bool add_jump(std::int64_t from, double size) noexcept {
    if (jumps_ >= 8)
      return false;
    jump_[jumps_++] = {from, size};
    return true;
  }
  [[nodiscard]] constexpr bool add_jump(const pulse_jump& moved) noexcept {
    return moved.from.finite() && moved.later_by.finite() &&
           add_jump(whole(moved.from), moved.later_by.seconds());
  }

private:
  // No pulse for `lasting` seconds from `from` on, and again each `every` unless that is 0.
  struct span {
    std::int64_t from, lasting, every;
  };
  static constexpr std::int64_t whole(timebase::fine_duration time) noexcept {
    const double seconds = time.seconds();
    return static_cast<std::int64_t>(seconds < 0 ? seconds - 0.5 : seconds + 0.5);
  }
  constexpr bool keep_outage(const span& kept) noexcept {
    if (outages_ >= 8)
      return false;
    outage_[outages_++] = kept;
    return true;
  }
  static constexpr double fmod_positive(double x, double m) noexcept {
    const double q = x / m;
    double f = x - static_cast<double>(static_cast<std::int64_t>(q)) * m;
    if (f < 0)
      f += m;
    if (f >= m)
      f -= m;
    return f;
  }
  static constexpr double ceil_positive(double x) noexcept {
    const auto i = static_cast<std::int64_t>(x);
    return static_cast<double>(x > static_cast<double>(i) ? i + 1 : i);
  }
  // sin(x) by its series after reduction to [-pi, pi] (enough for a diurnal model).
  static constexpr double sinusoid(double x) noexcept {
    const double two_pi = 2 * fmath::pi;
    x -= two_pi * static_cast<double>(static_cast<std::int64_t>(x / two_pi));
    if (x > fmath::pi)
      x -= two_pi;
    double term = x, sum = x;
    for (int k = 1; k < 12; ++k) {
      term *= -x * x / ((2 * k) * (2 * k + 1));
      sum += term;
    }
    return sum;
  }
  constexpr bool in_outage(std::int64_t k) const noexcept {
    for (std::size_t i = 0; i < outages_; ++i) {
      const span& gone = outage_[i];
      const std::int64_t since = k - gone.from;
      if (since >= 0 && (gone.every > 0 ? since % gone.every : since) < gone.lasting)
        return true;
    }
    return false;
  }
  constexpr double jump_at(std::int64_t k) const noexcept {
    double s = 0.0;
    for (std::size_t i = 0; i < jumps_; ++i)
      if (k >= jump_[i].from)
        s += jump_[i].size;
    return s;
  }

  receiver_params p_;
  normal_source rng_;
  double clock_phase_;
  double lasting_ = 0.0;   // the lasting error now
  bool k_started_ = false; // it has one
  span outage_[8]{};
  std::size_t outages_ = 0;
  struct jump {
    std::int64_t from;
    double size;
  } jump_[8]{};
  std::size_t jumps_ = 0;
};

// A counter at nominal frequency f_nom clocked by an oscillator whose phase is x (s) at
// true time t: it reads floor((t + x) f_nom), truncated to `bits` bits.
constexpr std::uint64_t capture_count(double t, double x, double f_nom, unsigned bits) noexcept {
  const double c = (t + x) * f_nom;
  const auto n = static_cast<std::uint64_t>(c < 0 ? 0 : c);
  return bits >= 64 ? n : (n & ((std::uint64_t{1} << bits) - 1));
}

} // namespace vtr::clocksim
