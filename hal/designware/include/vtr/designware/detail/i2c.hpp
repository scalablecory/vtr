// The bodies of i2c.hpp's bus_recovery and i2c_controller (the contract is there).
#pragma once

#include <vtr/designware/i2c.hpp>

namespace vtr::designware {

// --- bus_recovery -------------------------------------------------------------------------

template <i2c_lines Lines>
typename bus_recovery<Lines>::outcome bus_recovery<Lines>::finish(Lines& lines,
                                                                  outcome o) noexcept {
  lines.pull_scl(false);
  lines.pull_sda(false);
  lines.to_i2c();
  return o;
}

template <i2c_lines Lines>
typename bus_recovery<Lines>::outcome bus_recovery<Lines>::step(Lines& lines,
                                                                time::instant now) noexcept {
  if (now < due_)
    return outcome::running;
  switch (pc_) {
  case state::take:
    lines.to_gpio();
    if (lines.scl() && lines.sda()) { // idle (or another master's): leave it alone
      lines.to_i2c();
      return outcome::idle;
    }
    pc_ = state::wait_scl;
    waits_ = 0;
    [[fallthrough]];
  case state::wait_scl:
    if (!lines.scl()) { // a target stretching: bounded
      if (++waits_ > 20)
        return finish(lines, outcome::stuck);
      due_ = now + half_;
      return outcome::running;
    }
    waits_ = 0;
    if (lines.sda()) { // released: the STOP, SCL low first
      lines.pull_scl(true);
      pc_ = state::stop_scl;
    } else {
      if (pulses_ == 9)
        return finish(lines, outcome::stuck);
      lines.pull_scl(true);
      pc_ = state::pulse;
    }
    due_ = now + half_;
    return outcome::running;
  case state::pulse:
    lines.pull_scl(false);
    ++pulses_;
    pc_ = state::wait_scl;
    due_ = now + half_;
    return outcome::running;
  case state::stop_scl:
    lines.pull_sda(true);
    pc_ = state::stop_sda;
    due_ = now + half_;
    return outcome::running;
  case state::stop_sda:
    lines.pull_scl(false);
    pc_ = state::stop_rise;
    waits_ = 0;
    [[fallthrough]];
  case state::stop_rise:
    if (!lines.scl()) {
      if (++waits_ > 20)
        return finish(lines, outcome::stuck);
      due_ = now + half_;
      return outcome::running;
    }
    pc_ = state::stop_end;
    due_ = now + half_;
    return outcome::running;
  case state::stop_end:
    lines.pull_sda(false); // SDA rising while SCL is high: the STOP
    return finish(lines, lines.sda() ? outcome::freed : outcome::stuck);
  }
  return finish(lines, outcome::stuck);
}

// --- i2c_controller: set-up ------------------------------------------------------------------

template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
i2c::result<void> i2c_controller<B, Clock, Lines, Depth, Devices>::start() noexcept {
  using namespace i2c_regs;
  if (q_.in_flight() != 0)
    return std::unexpected(i2c::error::in_use);
  tx_depth_ = rx_depth_ = 0;
  if (!cfg_.valid())
    return std::unexpected(i2c::error::invalid_argument);
  if (rd(comp_type) != comp_type_value)
    return std::unexpected(i2c::error::fault);
  const std::uint32_t param = rd(comp_param_1);
  const i2c_fifo_depths d =
      param != 0 ? decode_comp_param_1(param) : i2c_fifo_depths{cfg_.fifo_depth, cfg_.fifo_depth};
  if (d.tx == 0)
    return std::unexpected(i2c::error::fault);
  wr(intr_mask, 0);
  mask_ = 0;
  wr(enable, 0); // the first transaction waits for IC_EN to clear
  programmed_ = {};
  tx_depth_ = d.tx;
  rx_depth_ = d.rx;
  return {};
}

template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
i2c::result<typename i2c_controller<B, Clock, Lines, Depth, Devices>::device>
i2c_controller<B, Clock, Lines, Depth, Devices>::attach(const i2c::device_config& cfg) noexcept {
  if (auto r = i2c::check_config(cfg); !r)
    return std::unexpected(r.error());
  if (!started())
    return std::unexpected(i2c::error::fault);
  const std::uint32_t limit = cfg.max_hz < cfg_.max_hz ? cfg.max_hz : cfg_.max_hz;
  const i2c_timing t = i2c_timing_for(cfg_.clock_hz, limit);
  if (cfg.address.ten_bit || !t.ok)
    return std::unexpected(i2c::error::unsupported);
  const auto a = static_cast<std::uint8_t>(cfg.address.value);
  for (const auto& b : bound_)
    if (b.used && b.address == a)
      return std::unexpected(i2c::error::in_use);
  for (auto& b : bound_)
    if (!b.used) {
      b = {a, true};
      return device(this, cfg, t);
    }
  return std::unexpected(i2c::error::no_buffer_space);
}

template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
io::result<bool>
i2c_controller<B, Clock, Lines, Depth, Devices>::submit(slot& s,
                                                        const detail::i2c_params& p) noexcept {
  if (!i2c::check(s.buffer.size(), p.msg))
    return std::unexpected(io::error::invalid_argument);
  if (!started()) // a start() after the attach was refused
    return std::unexpected(io::error::io_failure);
  s.payload.params = p;
  s.payload.cancel = false;
  s.payload.transferred = 0;
  q_.push(s);
  return false;
}

// --- i2c_controller: the event source ----------------------------------------------------------

template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
bool i2c_controller<B, Clock, Lines, Depth, Devices>::poll() noexcept {
  bool any = false;
  for (;;) {
    if (q_.complete_canceled(-static_cast<std::int64_t>(i2c::error::canceled))) {
      any = true;
      continue;
    }
    if (active_ == nullptr) {
      if (!start_next())
        break;
      continue;
    }
    const slot* before = active_;
    if (!step())
      break;
    any = any || active_ != before;
  }
  return any;
}

template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
time::instant i2c_controller<B, Clock, Lines, Depth, Devices>::next_due() const noexcept {
  if (q_.any_canceled())
    return time::instant::min(); // a queued one completes at the next poll()
  if (active_ == nullptr)
    return q_.empty() ? time::instant::max() : time::instant::min();
  switch (phase_) {
  case phase::running: {
    time::instant due = progress_at_ + cfg_.stretch_bound + byte_time();
    if (deadline_ < due)
      due = deadline_;
    if (!cfg_.interrupts && poll_due_ < due)
      due = poll_due_;
    return due;
  }
  case phase::recovering:
    return recovery_.due();
  default:
    return phase_due_;
  }
}

// --- i2c_controller: a transaction ------------------------------------------------------------

template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
std::uint32_t i2c_controller<B, Clock, Lines, Depth, Devices>::commands() const noexcept {
  return probe_ ? 1u : static_cast<std::uint32_t>(active_->buffer.size());
}

template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
time::duration i2c_controller<B, Clock, Lines, Depth, Devices>::byte_time() const noexcept {
  const std::uint32_t hz = active_ == nullptr ? 1 : active_->payload.params.timing.hz;
  return time::nanoseconds(static_cast<std::int64_t>(9'000'000'000ull / (hz == 0 ? 1 : hz)));
}

template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
bool i2c_controller<B, Clock, Lines, Depth, Devices>::start_next() noexcept {
  io::op_id id{};
  slot* s = q_.front(id);
  if (s == nullptr)
    return false;
  q_.pop();
  active_ = s;
  active_id_ = id;
  retried_ = disable_retried_ = false;
  begin(clock_->now());
  return true;
}

// Starts (or starts again) the active transaction: its counters, its bound, the disable.
template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
void i2c_controller<B, Clock, Lines, Depth, Devices>::begin(time::instant now) noexcept {
  const detail::i2c_params& p = active_->payload.params;
  probe_ = p.msg.count == 1 && p.msg.segments[0].bytes == 0;
  issued_ = got_ = taken_ = reads_issued_ = 0;
  reads_total_ = probe_ ? 1u : 0u;
  std::uint64_t clocks = 1; // START and address, nine clocks a byte, the STOP
  for (std::size_t i = 0; i < p.msg.count; ++i) {
    clocks += 10 + 9ull * p.msg.segments[i].bytes;
    if (p.msg.segments[i].kind == i2c::segment_kind::read)
      reads_total_ += p.msg.segments[i].bytes;
  }
  const std::uint64_t period = (1'000'000'000ull + p.timing.hz - 1) / p.timing.hz;
  deadline_ = now + time::nanoseconds(static_cast<std::int64_t>(2 * clocks * period)) +
              cfg_.stretch_bound + cfg_.slack;
  wr(i2c_regs::enable, 0);
  phase_ = phase::disabling;
  phase_due_ = now + cfg_.enable_bound;
}

template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
bool i2c_controller<B, Clock, Lines, Depth, Devices>::step() noexcept {
  const time::instant now = clock_->now();
  switch (phase_) {
  case phase::disabling:
    return step_disabling(now);
  case phase::running:
    return step_running(now);
  case phase::aborting:
    return step_aborting(now);
  case phase::recovering:
    return step_recovering(now);
  default:
    return complete(0, i2c::error::fault);
  }
}

template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
bool i2c_controller<B, Clock, Lines, Depth, Devices>::step_disabling(time::instant now) noexcept {
  const std::uint32_t st = rd(i2c_regs::enable_status);
  if (st == 0xffff'ffffu) {
    ++stats_.gone;
    return complete(0, i2c::error::fault);
  }
  if ((st & 1u) == 0) {
    program();
    phase_ = phase::running;
    progress_at_ = poll_due_ = now;
    return true;
  }
  if (now < phase_due_)
    return false;
  // Still on: the block holds a bus it cannot finish on. Free the lines and try once more.
  if constexpr (has_lines) {
    if (!disable_retried_) {
      disable_retried_ = true;
      taken_ = 0;
      return begin_recovery(i2c::error::timeout, now);
    }
  }
  return complete(0, i2c::error::timeout);
}

// Step 1 of the header comment, after IC_EN cleared. The counts and IC_CON are written only
// when they differ from what the block holds.
template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
void i2c_controller<B, Clock, Lines, Depth, Devices>::program() noexcept {
  using namespace i2c_regs;
  const detail::i2c_params& p = active_->payload.params;
  const i2c_timing& t = p.timing;
  if (!programmed_.ok || programmed_.hcnt != t.hcnt || programmed_.lcnt != t.lcnt ||
      programmed_.fast != t.fast || programmed_.spklen != t.spklen ||
      programmed_.sda_hold != t.sda_hold) {
    wr(con, con_master | (t.fast ? 2u : 1u) << con_speed_shift | con_restart_en |
                con_slave_disable | con_tx_empty_ctrl | con_rx_fifo_full_hld);
    wr(t.fast ? fs_scl_hcnt : ss_scl_hcnt, t.hcnt);
    wr(t.fast ? fs_scl_lcnt : ss_scl_lcnt, t.lcnt);
    wr(fs_spklen, t.spklen);
    wr(sda_hold, t.sda_hold);
    wr(tx_tl, tx_depth_ / 2);
    programmed_ = t;
  }
  wr(tar, p.config.address.value);
  (void)rd(clr_intr); // stale TX_ABRT and STOP_DET
  wr(enable, enable_enable);
  rx_tl_ = mask_ = ~0u; // written by update_mask as the transaction needs them
}

// IC_DATA_CMD for data byte i (see the header comment).
template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
std::uint32_t
i2c_controller<B, Clock, Lines, Depth, Devices>::command(std::uint32_t i) const noexcept {
  using namespace i2c_regs;
  if (probe_)
    return cmd_read | cmd_stop;
  const i2c::message& m = active_->payload.params.msg;
  std::uint32_t at = 0, cmd = 0;
  for (std::size_t s = 0; s < m.count; ++s) {
    if (i < at + m.segments[s].bytes) {
      if (m.segments[s].kind == i2c::segment_kind::read)
        cmd = cmd_read;
      else
        cmd = static_cast<std::uint32_t>(active_->buffer.bytes()[i]);
      if (i == at && s != 0)
        cmd |= cmd_restart;
      break;
    }
    at += m.segments[s].bytes;
  }
  if (i + 1 == commands())
    cmd |= cmd_stop;
  return cmd;
}

// The buffer index of the k-th read byte.
template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
std::uint32_t
i2c_controller<B, Clock, Lines, Depth, Devices>::read_index(std::uint32_t k) const noexcept {
  const i2c::message& m = active_->payload.params.msg;
  std::uint32_t at = 0;
  for (std::size_t s = 0; s < m.count; ++s) {
    if (m.segments[s].kind == i2c::segment_kind::read) {
      if (k < m.segments[s].bytes)
        return at + k;
      k -= m.segments[s].bytes;
    }
    at += m.segments[s].bytes;
  }
  return at;
}

// Commands while the TX FIFO has room and the RX FIFO room for every read issued.
template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
void i2c_controller<B, Clock, Lines, Depth, Devices>::feed(std::uint32_t txflr) noexcept {
  std::uint32_t room = tx_depth_ > txflr ? tx_depth_ - txflr : 0;
  while (room > 0 && issued_ < commands()) {
    const std::uint32_t cmd = command(issued_);
    if ((cmd & i2c_regs::cmd_read) != 0) {
      if (reads_issued_ - got_ >= rx_depth_)
        break;
      ++reads_issued_;
    }
    wr(i2c_regs::data_cmd, cmd);
    ++issued_;
    --room;
  }
}

template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
void i2c_controller<B, Clock, Lines, Depth, Devices>::drain(std::uint32_t rxflr) noexcept {
  std::span<std::byte> buf = active_->buffer.bytes();
  for (; rxflr > 0 && got_ < reads_issued_; --rxflr) {
    const std::uint32_t v = rd(i2c_regs::data_cmd);
    if (!probe_)
      buf[read_index(got_)] = static_cast<std::byte>(v & 0xffu);
    ++got_;
  }
}

// IC_INTR_MASK and IC_RX_TL for what the transaction waits on (the header comment's
// "Interrupts"); written only when they change.
template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
void i2c_controller<B, Clock, Lines, Depth, Devices>::update_mask() noexcept {
  using namespace i2c_regs;
  if (!cfg_.interrupts)
    return;
  std::uint32_t m = intr_tx_abrt | intr_stop_det;
  const std::uint32_t outstanding = reads_issued_ - got_;
  const bool blocked =
      issued_ < commands() && (command(issued_) & cmd_read) != 0 && outstanding >= rx_depth_;
  if (issued_ < commands() && !blocked)
    m |= intr_tx_empty;
  if (outstanding != 0) {
    m |= intr_rx_full;
    const std::uint32_t half = rx_depth_ / 2;
    const std::uint32_t tl = (outstanding < half ? outstanding : half) - 1;
    if (tl != rx_tl_) {
      wr(rx_tl, tl);
      rx_tl_ = tl;
    }
  }
  if (m != mask_) {
    wr(intr_mask, m);
    mask_ = m;
  }
}

template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
bool i2c_controller<B, Clock, Lines, Depth, Devices>::step_running(time::instant now) noexcept {
  using namespace i2c_regs;
  const std::uint32_t raw = rd(raw_intr_stat);
  if (raw == 0xffff'ffffu) {
    ++stats_.gone;
    force_disable();
    return complete(got_, i2c::error::fault);
  }
  if ((raw & intr_tx_abrt) != 0)
    return on_abort(rd(tx_abrt_source), now);
  bool moved = false;
  const std::uint32_t rx_level = rd(i2c_regs::rxflr);
  const std::uint32_t tx_level = rd(i2c_regs::txflr);
  if (rx_level > rx_depth_ || tx_level > tx_depth_) { // a FIFO level past its depth: the link
    ++stats_.gone;
    force_disable();
    return complete(got_, i2c::error::fault);
  }
  if (rx_level != 0) {
    const std::uint32_t before = got_;
    drain(rx_level);
    moved = got_ != before;
  }
  const std::uint32_t taken = issued_ - (tx_level < issued_ ? tx_level : issued_);
  if (taken != taken_) {
    taken_ = taken;
    moved = true;
  }
  feed(tx_level);
  if (moved)
    progress_at_ = now;
  if (issued_ == commands() && got_ == reads_total_ && (raw & intr_stop_det) != 0) {
    (void)rd(clr_stop_det);
    return complete(static_cast<std::uint32_t>(active_->buffer.size()), i2c::error{});
  }
  poll_due_ = now + byte_time();
  if (now >= deadline_ || now - progress_at_ >= cfg_.stretch_bound + byte_time()) {
    // No progress: a target stretching (SCL low) or the block stalled.
    bool scl_low = false;
    if constexpr (has_lines)
      scl_low = !lines_.scl();
    return begin_abort(scl_low ? i2c::error::clock_stretch_timeout : i2c::error::timeout, now);
  }
  update_mask();
  return false;
}

template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
bool i2c_controller<B, Clock, Lines, Depth, Devices>::begin_abort(i2c::error e,
                                                                  time::instant now) noexcept {
  pending_ = e;
  wr(i2c_regs::enable, i2c_regs::enable_enable | i2c_regs::enable_abort);
  phase_ = phase::aborting;
  phase_due_ = now + cfg_.stretch_bound;
  return true;
}

template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
bool i2c_controller<B, Clock, Lines, Depth, Devices>::step_aborting(time::instant now) noexcept {
  const std::uint32_t raw = rd(i2c_regs::raw_intr_stat);
  if (raw != 0xffff'ffffu && (raw & i2c_regs::intr_tx_abrt) != 0)
    return on_abort(rd(i2c_regs::tx_abrt_source), now);
  if (raw != 0xffff'ffffu && now < phase_due_)
    return false;
  // The ABORT never finished (SCL held low for good) or the link went: disabled by force.
  if (raw == 0xffff'ffffu)
    ++stats_.gone;
  ++stats_.forced_disables;
  force_disable();
  return complete(taken_ > 0 ? taken_ - 1 : 0, raw == 0xffff'ffffu ? i2c::error::fault : pending_);
}

// TX_ABRT (the header comment's "Failures").
template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
bool i2c_controller<B, Clock, Lines, Depth, Devices>::on_abort(std::uint32_t source,
                                                               time::instant now) noexcept {
  (void)rd(i2c_regs::clr_tx_abrt);
  if (source == 0xffff'ffffu) {
    ++stats_.gone;
    force_disable();
    return complete(got_, i2c::error::fault);
  }
  const abort_info a = decode_abort(source);
  // TX_FLUSH_CNT (12.2.17) counts the commands the abort dropped (unverified: that it counts
  // those written while the FIFO is held flushed, as Linux i2c-designware reads it).
  const std::uint32_t taken = issued_ > a.flushed ? issued_ - a.flushed : 0;
  const std::uint32_t rxflr = rd(i2c_regs::rxflr);
  if (rxflr <= rx_depth_)
    drain(rxflr);
  std::uint32_t moved = taken > 0 ? taken - 1 : 0; // the command that failed did not move
  i2c::error e = i2c::error::fault;
  switch (a.cause) {
  case abort_cause::address_nack:
    e = i2c::error::nack_address;
    break;
  case abort_cause::data_nack:
    e = i2c::error::nack_data;
    break;
  case abort_cause::arbitration_lost: // also SDA held low at START (unverified: Linux
                                      // i2c-designware's reading of ARB_LOST)
    e = i2c::error::arbitration_lost;
    break;
  case abort_cause::user: // the driver's ABORT: what was taken finished first
    e = phase_ == phase::aborting ? pending_ : i2c::error::fault;
    moved = taken;
    break;
  case abort_cause::other:
    break;
  }
  if (probe_)
    moved = 0;
  if (e == i2c::error::arbitration_lost && has_lines) {
    taken_ = moved;
    return begin_recovery(e, now);
  }
  return complete(moved, e);
}

template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
bool i2c_controller<B, Clock, Lines, Depth, Devices>::begin_recovery(i2c::error e,
                                                                     time::instant now) noexcept {
  pending_ = e;
  const std::uint32_t hz = active_->payload.params.timing.hz;
  time::duration half = time::nanoseconds(static_cast<std::int64_t>(500'000'000u / hz));
  if (half < time::microseconds(5))
    half = time::microseconds(5);
  recovery_.begin(now, half);
  phase_ = phase::recovering;
  return true;
}

// The outcome of the lines (see the header comment's "Stuck bus"); taken_ holds the bytes
// the transaction had moved.
template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
bool i2c_controller<B, Clock, Lines, Depth, Devices>::step_recovering(time::instant now) noexcept {
  using outcome = typename bus_recovery<Lines>::outcome;
  const outcome o = recovery_.step(lines_, now);
  if (o == outcome::running)
    return false;
  if (o == outcome::idle)
    return complete(taken_, pending_);
  ++stats_.recoveries;
  if (o == outcome::stuck) {
    ++stats_.stuck;
    return complete(taken_, i2c::error::bus_stuck);
  }
  if (taken_ == 0 && !retried_) { // nothing of it moved: it runs again
    retried_ = true;
    ++stats_.retries;
    begin(now);
    return true;
  }
  return complete(taken_, pending_);
}

template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
void i2c_controller<B, Clock, Lines, Depth, Devices>::force_disable() noexcept {
  wr(i2c_regs::enable, 0);
}

template <regs::bus B, time::clock Clock, i2c_lines Lines, std::size_t Depth, std::size_t Devices>
bool i2c_controller<B, Clock, Lines, Depth, Devices>::complete(std::uint32_t transferred,
                                                               i2c::error e) noexcept {
  if (cfg_.interrupts && mask_ != 0) {
    wr(i2c_regs::intr_mask, 0); // an idle block raises nothing (a latched STOP_DET included)
    mask_ = 0;
  }
  if (e == i2c::error::timeout)
    ++stats_.timeouts;
  else if (e == i2c::error::clock_stretch_timeout)
    ++stats_.stretch_timeouts;
  slot* s = std::exchange(active_, nullptr);
  const auto total = static_cast<std::uint32_t>(s->buffer.size());
  s->payload.transferred = transferred < total ? transferred : total;
  phase_ = phase::idle;
  q_.complete(active_id_, e == i2c::error{} ? 0 : -static_cast<std::int64_t>(e));
  return true;
}

} // namespace vtr::designware
