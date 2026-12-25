// The bodies of gpsdo::clock (clock.hpp).
#pragma once

#include <vtr/gpsdo/clock.hpp> // IWYU pragma: keep

namespace vtr::gpsdo {

constexpr const char* describe(event what) noexcept {
  switch (what) {
  case event::none:
    return "nothing happened";
  case event::pulses_stopped:
    return "no pulses: the clock goes on by itself";
  case event::pulses_back:
    return "the pulses are back";
  case event::pulse_refused:
    return "a pulse was far from where it should be: it is left out";
  case event::jumped:
    return "the pulses have moved: they are left out until they are steady";
  case event::settled:
    return "the pulses are steady again, where they were";
  case event::followed:
    return "the pulses stay where they moved to: the clock goes there, slowly";
  case event::started_again:
    return "the pulses come at another part of the second: the clock starts again";
  case event::other_name:
    return "the receiver counts its seconds differently: the old count is kept for now";
  case event::same_name:
    return "the receiver counts its seconds as before";
  case event::renamed:
    return "the receiver keeps to its other count of the seconds: the clock takes it";
  case event::dac_refused:
    return "the DAC did not take its setting";
  case event::dac_at_its_end:
    return "the DAC is at the end of its range";
  }
  return "unknown event";
}

constexpr const char* describe(mode now) noexcept {
  switch (now) {
  case mode::warmup:
    return "warming up";
  case mode::acquire:
    return "closing in";
  case mode::lock:
    return "locked";
  case mode::holdover:
    return "on its own";
  case mode::recovery:
    return "coming back";
  }
  return "unknown mode";
}

// What the loop below a clock is told.
inline discipline_config clock_loop_config(const clock_config& config) noexcept {
  const auto larger = [](double a, double b) { return a > b ? a : b; };
  const auto smaller = [](double a, double b) { return a < b ? a : b; };
  const auto& wanders = (*config.quartz).wanders;
  const double pull = fmath::fabs((*config.knob.pull).fraction());
  const double jitter = (*config.receiver.jitter).seconds();

  discipline_config loop;
  loop.ocxo = wanders;
  loop.warmup_noise.q1 = wanders.q1;
  loop.warmup_noise.q2 = larger(loop.warmup_noise.q2, wanders.q2);
  loop.warmup_noise.q3 = larger(loop.warmup_noise.q3, wanders.q3);
  loop.measurement_variance = jitter * jitter;
  // Below this time the quartz is steadier than the pulses, above it they are.
  loop.tc_lock = larger(loop.tc_acquire, crossover_time({.r = jitter * jitter}, wanders));
  loop.tc_recovery = smaller(loop.tc_recovery, loop.tc_lock);
  // The DAC ends the range, not the loop; from its middle to an end takes 100 s.
  loop.max_steer = 2 * pull;
  loop.max_slew = pull / 100;
  // What the frequency does by itself neither ends the lock's dwell nor holds the warm-up up.
  loop.lock_freq =
      larger(loop.lock_freq, 4 * (jitter / loop.tc_lock + fmath::sqrt(wanders.q2 * loop.tc_lock)));
  loop.warmup_drift = larger(loop.warmup_drift, 3 * fmath::sqrt(wanders.q2 / 600));
  loop.tempco_bound = (*config.quartz).per_kelvin.fraction();
  // One good pulse refused in a million: a person reads of each.
  loop.monitor.gate_alpha = 1e-6;
  return loop;
}

inline clock::clock(const clock_config& config) noexcept
    : config_(config), loop_(clock_loop_config(config)),
      pulses_({.capture_hz = config.timer_hz, .delay = config.receiver.cable.seconds()}),
      knob_(config.knob), dac_(config.knob.lowest, config.knob.highest),
      lasting_((*config.receiver.jitter).seconds()),
      steady_(clock_loop_config(config).tc_lock >= 300) {
  VTR_ASSERT(config.valid());
  code_ = middle();
}

inline std::int64_t clock::take(const clock_reading& seen) noexcept {
  ++status_.seconds;
  status_.event = event::none;
  if (started_)
    ++second_;
  const phase_sample pulse = sample(seen);
  if (!started_)
    return code_;

  const double jitter = (*config_.receiver.jitter).seconds();
  const double believed = lasting_or(lasting_.believed());
  const double variance = jitter * jitter + step() * step() / 12 + believed * believed;
  const double allowed = step() / 2 + 3 * believed;
  loop_.expect(variance, allowed);

  const auto expected = loop_.filter().state();
  const double surprise =
      pulse.phase + loop_.output_offset() - (expected[0] + expected[1] + expected[2] / 2);
  const source_state source_before = loop_.source();
  const gpsdo::mode mode_before = loop_.current_mode();
  const auto out = seen.celsius ? loop_.update(pulse, *seen.celsius) : loop_.update(pulse);

  if (pulse.valid) {
    if (locked_once_ && source_before == source_state::healthy)
      lasting_.add(surprise);
    if (seen.name)
      name(*seen.name);
    if (!out.used)
      ++status_.refused;
  }
  judge(pulse, out, source_before, surprise);
  learn_knob(mode_before, out.used);
  locked_once_ = locked_once_ || out.m == gpsdo::mode::lock;

  const double unsure = loop_.filter().variance(0);
  status_.mode = out.m;
  status_.off = timebase::ahead(timebase::s(out.phase));
  status_.good_to = status_.off.size() + promise(unsure);
  status_.lasting = timebase::s(lasting());
  // Beyond this a single pulse is refused, whatever its jitter; the loop learns a smaller
  // jump before the monitor has enough of them.
  status_.blind_below = timebase::s(allowed + 5 * fmath::sqrt(variance + unsure));

  if (!has_code_ || out.m == gpsdo::mode::warmup)
    return code_;
  const auto now = knob_.rate_at(static_cast<double>(code_));
  const auto change = timebase::fast(timebase::parts::from_fraction(out.request));
  return dac_.next(knob_.setting_for(now + change));
}

// The pulse as the loop wants it, with the second that it belongs to by the timer's count.
inline phase_sample clock::sample(const clock_reading& seen) noexcept {
  if (!seen.caught)
    return {};
  if (seen.correction && !seen.correction->finite()) {
    ++status_.refused;
    return {};
  }
  if (!started_) { // as if there had been one a second before
    started_ = true;
    anchor_ = static_cast<std::int64_t>(*seen.caught & mask());
    second_ = 0;
    last_pulse_ = -1;
    last_count_ = anchor_ - hz();
  }
  const std::int64_t expected = last_count_ + (second_ - last_pulse_) * hz();
  const std::int64_t off = apart(*seen.caught, expected);
  // Whole seconds off: second() was called more or less often than seconds have passed.
  const std::int64_t missed = (off + (off < 0 ? -hz() / 2 : hz() / 2)) / hz();
  const std::int64_t rest = off - missed * hz();
  const bool whole = missed != 0 && (rest < 0 ? -rest : rest) < hz() / 100;
  if (whole && missed <= 86'400) { // a day; more would keep the caller waiting
    for (std::int64_t i = 0; i < missed; ++i)
      loop_.update({});
    second_ += missed;
  }
  if (second_ <= last_pulse_)
    return {}; // the pulse of the last second, once more

  // The pulse came somewhere in the count that was caught: in its middle, on average.
  const double correction = step() / 2 + (seen.correction ? seen.correction->seconds() : 0.0);
  const std::int64_t count = expected + off;
  const phase_sample pulse = pulses_.add(static_cast<std::uint64_t>(count), second_, correction);
  if (pulse.valid) {
    astray_ = 0;
    last_count_ = count;
    last_pulse_ = second_;
    return pulse;
  }
  ++status_.refused;
  if (++astray_ < 60) {
    tell(event::pulse_refused);
  } else {
    start_again();
    tell(event::started_again);
  }
  return {};
}

// The pulses stay in another part of the second. The frequency and what was learned of the
// DAC and the receiver are kept.
inline void clock::start_again() noexcept {
  loop_ = discipline(clock_loop_config(config_));
  pulses_.restart();
  started_ = silent_ = locked_once_ = false;
  astray_ = others_ = 0;
  zero_.reset();
  other_.reset();
  status_.mode = gpsdo::mode::warmup;
  status_.good_to = timebase::s(fmath::inf);
}

// A minute of names that agree with each other weighs more than the clock's own count.
inline void clock::name(timebase::instant pulse) noexcept {
  const auto zero = pulse - timebase::duration::seconds(second_);
  if (!zero_)
    zero_ = zero;
  if (zero == *zero_) {
    if (others_ > 0)
      tell(event::same_name);
    others_ = 0;
    return;
  }
  if (others_ == 0)
    tell(event::other_name);
  others_ = others_ > 0 && zero == *other_ ? others_ + 1 : 1;
  other_ = zero;
  if (others_ >= 60) {
    zero_ = zero;
    others_ = 0;
    tell(event::renamed);
  }
}

inline void clock::judge(const phase_sample& pulse, const discipline_output& out,
                         source_state before, double surprise) noexcept {
  const source_state now = loop_.source();
  if (before == source_state::healthy && now == source_state::quarantined)
    tell(event::jumped);
  if (before == source_state::quarantined && now == source_state::healthy)
    tell(fmath::fabs(surprise) > status_.blind_below.seconds() ? event::followed : event::settled);
  if (out.last_fault == fault::outlier)
    tell(event::pulse_refused);
  if (out.m == gpsdo::mode::holdover && !pulse.valid && !silent_) {
    silent_ = true;
    tell(event::pulses_stopped);
  }
  if (silent_ && pulse.valid) {
    silent_ = false;
    tell(event::pulses_back);
  }
}

// What the DAC does is learned while the clock closes in for the first time: the frequency
// is known before the DAC moves and again after it. Once locked, the frequency stays right
// and the DAC follows the quartz's ageing, which would pass for a DAC that does nothing.
inline void clock::learn_knob(gpsdo::mode before, bool used) noexcept {
  if (locked_once_ || !has_code_ || !used || loop_.current_mode() == gpsdo::mode::warmup)
    return;
  const bool first = before == gpsdo::mode::warmup;
  closing_in_ = first ? 0 : closing_in_ + 1;
  const auto& filter = loop_.filter();
  const double pull = (*config_.knob.pull).fraction();
  const double known = 0.005 * pull;
  if (!first && filter.variance(1) > known * known)
    return;
  const auto rate = timebase::fast(timebase::parts::from_fraction(filter.state()[1]));
  for (int i = 0; i < (first ? 10 : 1); ++i)
    knob_.learn(static_cast<double>(code_), rate);
}

inline clock::pulled clock::between(std::int64_t before, std::int64_t code) const noexcept {
  const auto rate = [&](std::int64_t at) {
    return knob_.rate_at(static_cast<double>(at)).fast().fraction();
  };
  const double change = rate(code) - rate(before);
  // A step to and fro between two codes is known well enough.
  const double one = fmath::fabs((*config_.knob.pull).fraction()) / half_range();
  const double far = fmath::fabs(change) - 2 * one;
  return {change, far > 0 ? far * (locked_once_ || closing_in_ > 60 ? 0.02 : 1.0) : 0.0};
}

// The DAC has taken a code: the loop hears what that does, and how sure that is.
inline void clock::now_at(std::int64_t code) noexcept {
  if (has_code_) {
    const pulled did = between(code_, code);
    loop_.applied(did.change);
    if (did.doubt > 0)
      loop_.doubt_frequency(did.doubt);
  }
  const bool at_end = code == *config_.knob.lowest || code == *config_.knob.highest;
  if (at_end)
    tell(event::dac_at_its_end);
  has_code_ = true;
  code_ = code;
  status_.knob_used = fmath::fabs(static_cast<double>(code - middle())) / half_range();
}

inline timebase::fine_duration clock::promise(double variance) const noexcept {
  const double error = lasting();
  return timebase::s(2 * fmath::sqrt(variance + error * error + step() * step() / 12));
}

inline timebase::fine_duration clock::after(timebase::fine_duration time) const noexcept {
  if (!started_)
    return timebase::s(fmath::inf);
  const double spread = loop_.holdover_sigma(time.seconds());
  return status_.off.size() + promise(spread * spread);
}

inline std::optional<timebase::instant> clock::time_at(std::uint64_t count) const noexcept {
  if (!started_ || !zero_)
    return std::nullopt;
  const auto since = timebase::duration::ratio(apart(count, anchor_ + second_ * hz()), hz());
  // The step of closing in, to a femtosecond: it is some microseconds.
  constexpr std::int64_t femto = 1'000'000'000'000'000;
  const auto stepped = timebase::duration::ratio(
      static_cast<std::int64_t>(loop_.output_offset() * static_cast<double>(femto)), femto);
  return *zero_ + timebase::duration::seconds(second_) + since + stepped;
}

inline std::int64_t clock::apart(std::uint64_t count, std::int64_t from) const noexcept {
  const std::uint64_t ahead = (count - static_cast<std::uint64_t>(from)) & mask();
  return ahead > mask() / 2
             ? static_cast<std::int64_t>(ahead) - static_cast<std::int64_t>(mask()) - 1
             : static_cast<std::int64_t>(ahead);
}

} // namespace vtr::gpsdo
