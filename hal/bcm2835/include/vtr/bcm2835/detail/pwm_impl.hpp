// The bodies of pwm.hpp's functions. Their declarations and contracts are in `../pwm.hpp`,
// which includes this file at its end; included first, it includes pwm.hpp, which then
// finishes this file's definitions.
#pragma once

#include <vtr/bcm2835/pwm.hpp> // IWYU pragma: keep

namespace vtr::bcm2835 {

template <regs::bus B, time::clock Clock>
pwm_block<B, Clock>::pwm_block(B bus, cprman<B>& clocks, Clock& clock, const pwm_config& config)
    : bus_(bus), clocks_(&clocks), clock_(&clock) {
  const clock_desc& gen = clocks::pwm;
  const std::uint64_t source_hz = clocks.source_rate(config.source, gen.parents);
  const auto divisor = cprman<B>::divisor_for(gen, source_hz, config.hz, config.mash);
  if (!divisor)
    raise_clock(divisor.error());
  if (gpclk_peak_hz(source_hz, *divisor, config.mash) / 1000 > pwm_max_hz / 1000)
    raise<invalid_argument>(error::too_fast);
  if (const clock_state now = clocks.state(gen); now.enabled || now.busy)
    raise<state_conflict>(error::in_use);
  const auto rate = clocks.set_rate(gen, config.source, config.hz, config.mash);
  if (!rate)
    raise_clock(rate.error());
  hz_ = static_cast<std::uint32_t>(*rate);
  write_gap_ = ticks_time(pwm_write_clocks);
  wr(pwm_regs::ctl, 0); // with the clock running: the write crosses to its domain
  next_write_ = clock_->now() + write_gap_;
}

template <regs::bus B, time::clock Clock>
pwm_block<B, Clock>::~pwm_block() {
  wr(pwm_regs::ctl, 0);
  (void)clocks_->stop(clocks::pwm);
}

template <regs::bus B, time::clock Clock>
pwm::result<typename pwm_block<B, Clock>::channel>
pwm_block<B, Clock>::attach(std::uint32_t index) noexcept {
  if (index >= pwm_channels)
    return std::unexpected(pwm::error::invalid_argument);
  if (std::exchange(channels_[index].bound, true))
    return std::unexpected(pwm::error::in_use);
  return channel(this, index);
}

// Rounded up. 2^32 ticks of a nanosecond clock fit 63 bits.
template <regs::bus B, time::clock Clock>
time::duration pwm_block<B, Clock>::ticks_time(std::uint32_t ticks) const noexcept {
  return time::nanoseconds(
      static_cast<std::int64_t>((std::uint64_t{ticks} * 1'000'000'000u + hz_ - 1) / hz_));
}

template <regs::bus B, time::clock Clock>
bool pwm_block<B, Clock>::poll() noexcept {
  bool any = false;
  for (bool progress = true; progress;) {
    progress = false;
    for (channel_state& state : channels_)
      while (state.slot.service())
        any = progress = true;
    const time::instant now = clock_->now();
    for (channel_state& state : channels_)
      if (state.waiting && now >= state.boundary) {
        state.waiting = state.pending = false;
        state.period = state.longest = state.range;
        state.slot.boundary();
        progress = true;
      }
    if (write_.active) {
      progress = step_write(now) || progress;
      continue;
    }
    if (now < next_write_)
      continue;
    if (!ctl_known_) {
      begin_write(write_.channel, pwm_regs::ctl, ctl_, now); // the channel whose write failed
      continue;
    }
    for (std::uint32_t i = 0; i < pwm_channels && !write_.active; ++i) {
      const std::uint32_t index = (first_ + i) % pwm_channels;
      progress = plan(index, now) || progress;
    }
  }
  return any;
}

template <regs::bus B, time::clock Clock>
time::instant pwm_block<B, Clock>::next_due() const noexcept {
  time::instant due = write_.active || !ctl_known_ ? next_write_ : time::instant::max();
  for (std::uint32_t index = 0; index < pwm_channels; ++index) {
    const channel_state& state = channels_[index];
    if (state.slot.due())
      return clock_->now();
    const time::instant at = state.waiting ? state.boundary : next_write_;
    if ((state.waiting || wants(index)) && at < due)
      due = at;
  }
  return due;
}

template <regs::bus B, time::clock Clock>
bool pwm_block<B, Clock>::wants(std::uint32_t index) const noexcept {
  const channel_state& state = channels_[index];
  if (state.waiting)
    return false;
  // Once its duty of 0 is in effect, a channel disabled with normal polarity is stopped.
  const bool to_stop = on(index) && !inverted(index) && !state.slot.target().enabled;
  return state.slot.dirty() || state.slot.committed() || state.pending || to_stop;
}

template <regs::bus B, time::clock Clock>
void pwm_block<B, Clock>::begin_write(std::uint32_t index, std::uint32_t offset,
                                      std::uint32_t value, time::instant now) noexcept {
  write_ = {.active = true,
            .cleared = false,
            .channel = static_cast<std::uint8_t>(index),
            .tries = 1,
            .offset = offset,
            .value = value};
  channels_[index].last_write = now;
  first_ = (index + 1) % pwm_channels;
  wr(offset, value);
  next_write_ = now + write_gap_;
}

template <regs::bus B, time::clock Clock>
bool pwm_block<B, Clock>::step_write(time::instant now) noexcept {
  if (now < next_write_)
    return false;
  next_write_ = now + write_gap_;
  if (write_.cleared) {
    write_.cleared = false;
    channels_[write_.channel].last_write = now;
    wr(write_.offset, write_.value);
    return true;
  }
  if ((rd(pwm_regs::sta) & pwm_regs::sta_berr) == 0) {
    next_write_ = now; // the gap has passed: the next write may follow at once
    write_.active = false;
    written();
    return true;
  }
  ++bus_errors_;
  wr(pwm_regs::sta, pwm_regs::sta_berr);
  if (write_.offset == pwm_regs::ctl) { // either channel may have stopped, or started anew
    ctl_upset_ = true;
    for (channel_state& each : channels_)
      each.waiting = each.anchored = false; // `pending` stays: the wait begins again
  }
  if (write_.tries++ < pwm_write_tries) {
    write_.cleared = true;
    return true;
  }
  // Given up: the register may hold anything.
  ++faults_;
  write_.active = false;
  channel_state& state = channels_[write_.channel];
  if (write_.offset == pwm_regs::ctl)
    ctl_known_ = false;
  else if (write_.offset == pwm_regs::rng(write_.channel))
    state.range_known = false;
  else
    state.duty_known = false;
  state.anchored = false;
  state.slot.fail(pwm::error::fault);
  next_write_ = now + pwm_retry;
  return true;
}

// The write under way holds: what it changed.
template <regs::bus B, time::clock Clock>
void pwm_block<B, Clock>::written() noexcept {
  channel_state& state = channels_[write_.channel];
  const bool ran = on(write_.channel);
  if (write_.offset == pwm_regs::ctl) {
    ctl_ = write_.value;
    ctl_known_ = true;
    if (std::exchange(ctl_upset_, false))
      for (channel_state& each : channels_)
        each.last_write = state.last_write;
    if (!ran && on(write_.channel)) { // started: its first period began within the gap
      state.anchored = true;
      state.anchor = state.last_write;
      state.period = state.longest = state.range;
      state.pending = false;
    }
    return;
  }
  if (write_.offset == pwm_regs::rng(write_.channel)) {
    state.range = write_.value;
    state.range_known = true;
    if (state.range > state.longest)
      state.longest = state.range;
  } else {
    state.duty = write_.value;
    state.duty_known = true;
  }
  state.pending = ran;
}

template <regs::bus B, time::clock Clock>
bool pwm_block<B, Clock>::plan(std::uint32_t index, time::instant now) noexcept {
  channel_state& state = channels_[index];
  if (!wants(index))
    return false;
  if (state.slot.dirty())
    state.slot.commit(); // nothing written below is written back
  const pwm::waveform target = state.slot.target();
  const bool committed = state.slot.committed();
  const bool invert = target.polarity == pwm::polarity::inverted;
  const bool run = target.enabled || invert;    // whether the channel is to go on running
  if (on(index) && invert != inverted(index)) { // through the inactive level
    if (!state.duty_known || state.duty != 0)
      begin_write(index, pwm_regs::dat(index), 0, now);
    else if (state.pending)
      wait_boundary(state);
    else
      begin_control(index, run, invert, now);
    return true;
  }
  if (!on(index) && !run) { // stopped, as it is to be
    state.slot.written();
    state.slot.boundary();
    return true;
  }
  std::uint32_t range = pwm_idle_ticks, duty = 0;
  if (target.enabled) {
    range = static_cast<std::uint32_t>(pwm::to_ticks(target.period_ns, hz_));
    duty = static_cast<std::uint32_t>(pwm::to_ticks(target.duty_ns, hz_));
    duty = duty < range ? duty : range;
  }
  const bool set_range = !state.range_known || state.range != range;
  const bool set_duty = !state.duty_known || state.duty != duty;
  if (set_range && (!set_duty || (state.duty_known && state.duty <= range)))
    begin_write(index, pwm_regs::rng(index), range, now);
  else if (set_duty)
    begin_write(index, pwm_regs::dat(index), duty, now);
  else if (!on(index) || (!run && !committed && !state.pending))
    begin_control(index, run, invert, now);
  else {
    if (committed)
      state.slot.written();
    if (state.pending)
      wait_boundary(state);
    else
      state.slot.boundary(); // the registers held it already
  }
  return true;
}

template <regs::bus B, time::clock Clock>
void pwm_block<B, Clock>::begin_control(std::uint32_t index, bool run, bool invert,
                                        time::instant now) noexcept {
  using namespace pwm_regs;
  const std::uint32_t mine = run ? ctl_pwen | ctl_msen | (invert ? ctl_pola : 0u) : 0u;
  const std::uint32_t others = ctl_ & ~(0xffu << ctl_shift(index));
  begin_write(index, ctl, others | (mine << ctl_shift(index)), now);
}

// The channel waits until what was written last is in effect: the end of the running period
// where that is known, else a whole period from the last write.
template <regs::bus B, time::clock Clock>
void pwm_block<B, Clock>::wait_boundary(channel_state& state) noexcept {
  const time::instant ends = state.anchor + ticks_time(state.period);
  if (state.anchored && state.last_write + write_gap_ < ends) {
    state.anchor = ends;
    state.boundary = ends + write_gap_;
  } else { // an anchor left behind here only ever gives an end that has passed
    state.boundary = state.last_write + ticks_time(state.longest) + write_gap_;
  }
  state.waiting = true;
}

} // namespace vtr::bcm2835
