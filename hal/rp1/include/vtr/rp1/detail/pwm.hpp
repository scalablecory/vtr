// The bodies of pwm.hpp's pwm_block (the contract is there).
#pragma once

#include <vtr/rp1/pwm.hpp>

namespace vtr::rp1 {

template <window W, time::clock Clock>
pwm::result<void> pwm_block<W, Clock>::start() noexcept {
  using namespace pwm_regs;
  if (!is_pwm(p_.id()) || !cfg_.valid())
    return std::unexpected(pwm::error::invalid_argument);
  if (bound_ != 0)
    return std::unexpected(pwm::error::in_use);
  started_ = false;
  const std::uint32_t hz = p_.clock_hz();
  if (hz == 0 || hz > 1'000'000'000u)
    return std::unexpected(pwm::error::unsupported);
  if (rd(global_ctrl) == 0xffff'ffffu) {
    ++stats_.gone;
    return std::unexpected(pwm::error::fault);
  }
  wr(inte, 0);
  inte_ = 0;
  for (std::uint32_t n = 0; n < pwm_channels; ++n) {
    wr(chan_ctrl(n), mode_zero);
    ch_[n].at = stage::off;
    ch_[n].invert = false;
    ch_[n].range = ch_[n].duty = 0;
    ch_[n].period_ticks = 0;
  }
  global_ = 0;
  wr(global_ctrl, set_update); // every channel stopped, CTRL latched
  wr(intr, reload_mask);
  started_ = true;
  return {};
}

template <window W, time::clock Clock>
pwm::result<typename pwm_block<W, Clock>::channel>
pwm_block<W, Clock>::attach(std::uint32_t index) noexcept {
  if (index >= pwm_channels)
    return std::unexpected(pwm::error::invalid_argument);
  if (!started_)
    return std::unexpected(pwm::error::fault);
  if ((bound_ >> index & 1u) != 0)
    return std::unexpected(pwm::error::in_use);
  bound_ |= 1u << index;
  return channel(this, index);
}

// A period of `period_ticks` counts in nanoseconds, saturated (2^32 counts at 1 Hz).
template <window W, time::clock Clock>
time::duration pwm_block<W, Clock>::overflow_bound(std::uint64_t period_ticks) const noexcept {
  const std::uint64_t ns = period_ticks * 1'000'000'000u / p_.clock_hz();
  return time::nanoseconds(static_cast<std::int64_t>(ns)) * 2 + cfg_.slack;
}
template <window W, time::clock Clock>
time::duration pwm_block<W, Clock>::overflow_poll(std::uint64_t period_ticks) const noexcept {
  const std::uint64_t ns = period_ticks * 1'000'000'000u / p_.clock_hz() / 2;
  return ns < 1'000 ? time::microseconds(1) : time::nanoseconds(static_cast<std::int64_t>(ns));
}

template <window W, time::clock Clock>
bool pwm_block<W, Clock>::poll() noexcept {
  using namespace pwm_regs;
  ++epoch_;
  const time::instant now = clock_->now();
  bool overflow_wait = false, update_wait = false;
  for (const chan_state& c : ch_) {
    overflow_wait = overflow_wait || c.at == stage::load || c.at == stage::quiet;
    update_wait = update_wait || c.at == stage::starting || c.at == stage::stopping;
  }
  std::uint32_t raw = overflow_wait ? rd(intr) : 0;
  const std::uint32_t global = update_wait ? rd(global_ctrl) : 0;
  if (raw == 0xffff'ffffu || global == 0xffff'ffffu)
    ++stats_.gone;
  bool any = false;
  for (std::uint32_t n = 0; n < pwm_channels; ++n) {
    chan_state& c = ch_[n];
    for (int round = 0; round < 4; ++round) { // a resumed apply may apply again
      bool resumed = false;
      while (c.slot.service())
        resumed = any = true;
      const stage before = c.at;
      const bool dirty = c.slot.dirty();
      step(n, now, raw, global);
      while (c.slot.service())
        resumed = any = true;
      if (!resumed && c.at == before && c.slot.dirty() == dirty)
        break;
    }
  }
  update_mask();
  p_.acknowledge(0);
  return any;
}

template <window W, time::clock Clock>
void pwm_block<W, Clock>::step(std::uint32_t n, time::instant now, std::uint32_t& raw,
                               std::uint32_t global) noexcept {
  using namespace pwm_regs;
  chan_state& chan = ch_[n];
  switch (chan.at) {
  case stage::load:
  case stage::quiet:
    if (chan.begun == epoch_)
      return; // INTR was read before this wait's clear
    if (raw == 0xffff'ffffu) {
      fail(n, pwm::error::fault);
      return;
    }
    if (raw & reload(n)) {
      wr(intr, reload(n));
      raw &= ~reload(n);
      chan.at = stage::running;
      chan.period_ticks = std::uint64_t{chan.range} + 1;
      chan.slot.boundary(); // what the shadow held is in effect (nothing new for a quiet one)
      plan(n, now);
      return;
    }
    wait_on(n, now, chan.deadline,
            cfg_.interrupts ? chan.deadline : now + overflow_poll(chan.period_ticks));
    return;
  case stage::starting:
  case stage::stopping:
    if (chan.begun == epoch_)
      return; // GLOBAL_CTRL was read before this SET_UPDATE
    if (global == 0xffff'ffffu) {
      fail(n, pwm::error::fault);
      return;
    }
    if ((global & set_update) == 0) {
      const bool started = chan.at == stage::starting;
      chan.at = started ? stage::running : stage::off;
      chan.period_ticks = started ? std::uint64_t{chan.range} + 1 : 0;
      chan.slot.boundary();
      plan(n, now);
      return;
    }
    wait_on(n, now, chan.deadline, now + cfg_.update_poll);
    return;
  case stage::off:
  case stage::running:
    plan(n, now);
    return;
  }
}

// A wait that saw nothing: timeout at its bound, else the next poll (never past the bound).
template <window W, time::clock Clock>
void pwm_block<W, Clock>::wait_on(std::uint32_t n, time::instant now, time::instant deadline,
                                  time::instant next) noexcept {
  if (now >= deadline) {
    ++stats_.timeouts;
    fail(n, pwm::error::timeout);
    return;
  }
  ch_[n].due = next > deadline ? deadline : next;
}

// From a stopped or running channel, the next step toward the slot's target (the header
// comment's cases).
template <window W, time::clock Clock>
void pwm_block<W, Clock>::plan(std::uint32_t n, time::instant now) noexcept {
  chan_state& chan = ch_[n];
  if (chan.slot.dirty())
    chan.slot.commit(); // nothing written below is written back
  const pwm::waveform target = chan.slot.target();
  const bool committed = chan.slot.committed();
  const bool inv = target.polarity == pwm::polarity::inverted;
  if (chan.at == stage::off) {
    if (!committed)
      return;
    if (target.enabled) {
      begin_start(n, target, now);
    } else if (inv != chan.invert) {
      chan.slot.written(); // in effect once CTRL's INVERT is latched
      begin_stop(n, inv, now);
    } else {
      chan.slot.written();
      chan.slot.boundary();
    }
    return;
  }
  if (target.enabled && inv == chan.invert) {
    if (committed)
      load(n, target, now);
    return;
  }
  // Disabled, or another polarity: to the inactive level at an overflow, then stopped.
  const bool disable_here = !target.enabled && inv == chan.invert;
  if (chan.duty != 0) {
    wr(pwm_regs::chan_duty(n), 0);
    chan.duty = 0;
    if (disable_here && committed)
      chan.slot.written(); // in effect at the overflow
    begin_wait(n, stage::quiet, now);
    return;
  }
  if (disable_here && committed) {
    chan.slot.written(); // DUTY 0 is in effect already
    chan.slot.boundary();
  } else if (!target.enabled && committed) {
    chan.slot.written(); // in effect once the stop latches the other INVERT
  }
  begin_stop(n, inv, now);
}

// A running channel's new RANGE and DUTY, in effect at its next overflow.
template <window W, time::clock Clock>
void pwm_block<W, Clock>::load(std::uint32_t n, const pwm::waveform& w,
                               time::instant now) noexcept {
  chan_state& c = ch_[n];
  const auto range = static_cast<std::uint32_t>(ticks(w.period_ns) - 1);
  const auto duty = static_cast<std::uint32_t>(ticks(w.duty_ns));
  c.slot.written();
  if (range == c.range && duty == c.duty) {
    c.slot.boundary(); // the registers already hold it
    return;
  }
  wr(pwm_regs::chan_range(n), range);
  wr(pwm_regs::chan_duty(n), duty);
  c.range = range;
  c.duty = duty;
  begin_wait(n, stage::load, now);
}

template <window W, time::clock Clock>
void pwm_block<W, Clock>::begin_start(std::uint32_t n, const pwm::waveform& w,
                                      time::instant now) noexcept {
  using namespace pwm_regs;
  chan_state& c = ch_[n];
  c.invert = w.polarity == pwm::polarity::inverted;
  c.range = static_cast<std::uint32_t>(ticks(w.period_ns) - 1);
  c.duty = static_cast<std::uint32_t>(ticks(w.duty_ns));
  wr(chan_ctrl(n), mode_trailing_edge | (c.invert ? ctrl_invert : 0u));
  wr(chan_range(n), c.range);
  wr(chan_duty(n), c.duty);
  wr(chan_phase(n), 0);
  global_ |= chan_en(n);
  wr(global_ctrl, global_ | set_update);
  c.slot.written();
  c.at = stage::starting;
  c.deadline = now + cfg_.update_bound;
  c.due = now + cfg_.update_poll;
  c.begun = epoch_;
}

template <window W, time::clock Clock>
void pwm_block<W, Clock>::begin_stop(std::uint32_t n, bool invert, time::instant now) noexcept {
  using namespace pwm_regs;
  chan_state& c = ch_[n];
  c.invert = invert;
  wr(chan_ctrl(n), mode_zero | (invert ? ctrl_invert : 0u));
  global_ &= ~chan_en(n);
  wr(global_ctrl, global_ | set_update);
  c.at = stage::stopping;
  c.deadline = now + cfg_.update_bound;
  c.due = now + cfg_.update_poll;
  c.begun = epoch_;
}

template <window W, time::clock Clock>
void pwm_block<W, Clock>::begin_wait(std::uint32_t n, stage kind, time::instant now) noexcept {
  chan_state& c = ch_[n];
  wr(pwm_regs::intr, pwm_regs::reload(n)); // after the writes: the next overflow takes them
  c.at = kind;
  c.deadline = now + overflow_bound(c.period_ticks);
  c.due = cfg_.interrupts ? c.deadline : now + overflow_poll(c.period_ticks);
  c.begun = epoch_;
}

// A wait that failed: the applies waiting complete with `e`, and the waveform in effect is
// written again from the stage the channel is taken to be in. A start that never latched
// has its CHANn_EN cleared, so a clock that comes back does not start the channel.
template <window W, time::clock Clock>
void pwm_block<W, Clock>::fail(std::uint32_t n, pwm::error e) noexcept {
  using namespace pwm_regs;
  chan_state& c = ch_[n];
  if (c.at == stage::starting) {
    global_ &= ~chan_en(n);
    wr(global_ctrl, global_ | set_update);
  }
  c.at = c.at == stage::starting || c.at == stage::stopping ? stage::off : stage::running;
  c.slot.fail(e);
}

template <window W, time::clock Clock>
void pwm_block<W, Clock>::update_mask() noexcept {
  if (!cfg_.interrupts)
    return;
  std::uint32_t mask = 0;
  for (std::uint32_t n = 0; n < pwm_channels; ++n)
    if (ch_[n].at == stage::load || ch_[n].at == stage::quiet)
      mask |= pwm_regs::reload(n);
  if (mask != inte_) {
    wr(pwm_regs::inte, mask);
    inte_ = mask;
  }
}

template <window W, time::clock Clock>
time::instant pwm_block<W, Clock>::next_due() const noexcept {
  time::instant due = time::instant::max();
  for (const chan_state& c : ch_) {
    const bool idle = c.at == stage::off || c.at == stage::running;
    if (c.slot.due() || (idle && c.slot.dirty()))
      return time::instant::min(); // an apply to complete or to start
    if (idle)
      continue;
    if (c.due < due)
      due = c.due;
  }
  return due;
}

} // namespace vtr::rp1
