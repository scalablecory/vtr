// The bodies of bsc.hpp's functions. Their declarations and contracts are in
// `../bsc.hpp`, which includes this file at its end; included first, it includes
// bsc.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/bcm2835/bsc.hpp> // IWYU pragma: keep

namespace vtr::bcm2835 {

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
io::result<bool> bsc<B, Clock, Depth, Devices, Interrupts, Lines>::transfer_ops::submit(
    bsc& c, slot& s, const params_type& p) noexcept {
  return c.submit(s, p);
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
auto bsc<B, Clock, Depth, Devices, Interrupts, Lines>::transfer_ops::finish(bsc&, slot& s) noexcept
    -> result_type {
  i2c::result<void> st{};
  if (0 > s.result)
    st = std::unexpected(static_cast<i2c::error>(-s.result));
  return {st, s.payload.transferred, std::move(s.buffer)};
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
auto bsc<B, Clock, Depth, Devices, Interrupts, Lines>::transfer_ops::fail(
    io::error e, vtr::lease&& bytes) noexcept -> result_type {
  return {std::unexpected(e == io::error::no_buffer_space ? i2c::error::no_buffer_space
                          : e == io::error::canceled      ? i2c::error::canceled
                          : e == io::error::unsupported   ? i2c::error::unsupported
                                                          : i2c::error::invalid_argument),
          0, std::move(bytes)};
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
auto bsc<B, Clock, Depth, Devices, Interrupts, Lines>::device::operator=(device&& o) noexcept
    -> device& {
  if (this != &o) {
    reset();
    c_ = std::exchange(o.c_, nullptr);
    cfg_ = o.cfg_;
    cdiv_ = o.cdiv_;
  }
  return *this;
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
auto bsc<B, Clock, Depth, Devices, Interrupts, Lines>::device::transfer(vtr::lease bytes,
                                                                        const i2c::message& m,
                                                                        io::cancel_token t) noexcept
    -> io::slot_awaiter<transfer_ops> {
  return {*c_, std::move(bytes), detail::bsc_params{cfg_, cdiv_, m}, t};
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
std::uint32_t bsc<B, Clock, Depth, Devices, Interrupts, Lines>::device::clock_hz() const noexcept {
  return c_ == nullptr ? 0 : c_->cfg_.core_hz / cdiv_;
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
void bsc<B, Clock, Depth, Devices, Interrupts, Lines>::device::reset() noexcept {
  if (c_ != nullptr)
    c_->unbind(cfg_.address);
  c_ = nullptr;
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
bsc<B, Clock, Depth, Devices, Interrupts, Lines>::bsc(B bus, Clock& clock, const bsc_config& cfg,
                                                      Lines lines) noexcept
    : bus_(bus), clock_(&clock), cfg_(cfg), watch_{lines} {
  stop_controller();
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
auto bsc<B, Clock, Depth, Devices, Interrupts, Lines>::attach(
    const i2c::device_config& cfg) noexcept -> i2c::result<device> {
  if (auto r = i2c::check_config(cfg); !r)
    return std::unexpected(r.error());
  const std::uint32_t limit = cfg.max_hz < cfg_.max_hz ? cfg.max_hz : cfg_.max_hz;
  const std::uint32_t cdiv = bsc_divider(cfg_.core_hz, limit);
  if (cfg.address.ten_bit || cdiv == 0 || cfg_.core_hz == 0)
    return std::unexpected(i2c::error::unsupported);
  for (const auto& b : bound_)
    if (b.used && b.a == cfg.address)
      return std::unexpected(i2c::error::in_use);
  for (auto& b : bound_)
    if (!b.used) {
      b = {cfg.address, true};
      return device(this, cfg, cdiv);
    }
  return std::unexpected(i2c::error::no_buffer_space);
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
bool bsc<B, Clock, Depth, Devices, Interrupts, Lines>::poll() noexcept {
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
    if (!step())
      break;
    any = true;
  }
  return any;
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
time::instant bsc<B, Clock, Depth, Devices, Interrupts, Lines>::next_due() const noexcept {
  if (q_.any_canceled())
    return time::instant::min();
  if constexpr (Interrupts)
    if (active_ != nullptr && wake_.at < deadline_)
      return wake_.at;
  if (active_ != nullptr)
    return deadline_;
  return q_.empty() ? time::instant::max() : time::instant::min();
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
const io::op_table_stats&
bsc<B, Clock, Depth, Devices, Interrupts, Lines>::table_stats() const noexcept {
  return q_.table().stats();
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
void bsc<B, Clock, Depth, Devices, Interrupts, Lines>::unbind(i2c::address a) noexcept {
  for (auto& b : bound_)
    if (b.used && b.a == a)
      b.used = false;
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
void bsc<B, Clock, Depth, Devices, Interrupts, Lines>::wr(std::uint32_t off,
                                                          std::uint32_t v) noexcept {
  bus_.template write<std::uint32_t>(off, v);
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
void bsc<B, Clock, Depth, Devices, Interrupts, Lines>::stop_controller() noexcept {
  wr(bsc_regs::c, bsc_regs::c_clear);
  wr(bsc_regs::s, bsc_regs::s_clkt | bsc_regs::s_err | bsc_regs::s_done);
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
io::result<bool>
bsc<B, Clock, Depth, Devices, Interrupts, Lines>::submit(slot& s,
                                                         const detail::bsc_params& p) noexcept {
  if (!i2c::check(s.buffer.size(), p.msg))
    return std::unexpected(io::error::invalid_argument);
  for (std::size_t i = 0; i < p.msg.count; ++i) {
    const auto& seg = p.msg.segments[i];
    if (seg.bytes > bsc_max_segment ||
        (seg.kind == i2c::segment_kind::read && i + 1 != p.msg.count))
      return std::unexpected(io::error::unsupported);
  }
  s.payload.p = p;
  s.payload.cancel = false;
  s.payload.transferred = 0;
  q_.push(s);
  return false;
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
bool bsc<B, Clock, Depth, Devices, Interrupts, Lines>::reading() const noexcept {
  return active_->payload.p.msg.segments[seg_].kind == i2c::segment_kind::read;
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
void bsc<B, Clock, Depth, Devices, Interrupts, Lines>::start_segment() noexcept {
  std::uint32_t start = bsc_regs::c_i2cen | bsc_regs::c_st | (reading() ? bsc_regs::c_read : 0u);
  if constexpr (Interrupts)
    start |= bsc_regs::c_intd | (reading() ? bsc_regs::c_intr : bsc_regs::c_intt);
  wr(bsc_regs::dlen, seg_len());
  wr(bsc_regs::c, start);
  pos_ = 0;
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
void bsc<B, Clock, Depth, Devices, Interrupts, Lines>::wake_for_restart(
    time::instant seen, std::uint32_t left) noexcept {
  wake_.at = seen + half_clocks(18ull * left - 9);
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
time::duration
bsc<B, Clock, Depth, Devices, Interrupts, Lines>::half_clocks(std::uint64_t n) const noexcept {
  const std::uint32_t hz = cfg_.core_hz / active_->payload.p.cdiv;
  return time::nanoseconds(static_cast<std::int64_t>(n * 500'000'000ull / hz + 1));
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
bool bsc<B, Clock, Depth, Devices, Interrupts, Lines>::start_next() noexcept {
  io::op_id id{};
  slot* s = q_.front(id);
  if (s == nullptr)
    return false;
  q_.pop();
  active_ = s;
  active_id_ = id;
  if (quiet_or_wait(watch::before_start))
    begin();
  return true;
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
bool bsc<B, Clock, Depth, Devices, Interrupts, Lines>::quiet_or_wait(
    [[maybe_unused]] watch when) noexcept {
  if constexpr (!std::is_same_v<Lines, no_lines>)
    if (!watch_.lines.idle()) {
      watch_.waits = when;
      deadline_ = clock_->now() + half_clocks(2);
      if constexpr (Interrupts)
        wake_ = {};
      return false;
    }
  return true;
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
bool bsc<B, Clock, Depth, Devices, Interrupts, Lines>::look_again() noexcept {
  const bool over = clock_->now() >= deadline_; // before the look, so one comes after the time
  const bool high = watch_.lines.idle();
  if (!high && !over)
    return false;
  const watch when = std::exchange(watch_.waits, watch::none);
  if (!high)
    return complete(0, i2c::error::bus_stuck);
  if (when == watch::after_stop)
    return complete(at_ + pos_, i2c::error{});
  begin();
  return true;
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
void bsc<B, Clock, Depth, Devices, Interrupts, Lines>::begin() noexcept {
  const detail::bsc_params& p = active_->payload.p;
  const std::uint32_t cdiv = p.cdiv;
  const std::uint32_t fedl = cdiv / 16 > 1 ? cdiv / 16 : 1, redl = cdiv / 4 > 1 ? cdiv / 4 : 1;
  const std::uint32_t hz = cfg_.core_hz / cdiv;
  std::uint64_t tout = static_cast<std::uint64_t>(cfg_.stretch_bound.ns) * hz / 1'000'000'000u;
  tout = tout < 1 ? 1 : tout > 0xffff ? 0xffff : tout;
  wr(bsc_regs::div, cdiv);
  wr(bsc_regs::del, (fedl << 16) | redl);
  wr(bsc_regs::clkt, static_cast<std::uint32_t>(tout));
  wr(bsc_regs::a, p.config.address.value);
  stop_controller(); // the FIFO cleared, the status too
  // The bound: twice the bus time (START, address and 9 clocks a byte for each
  // segment, STOP), the stretch bound and the slack.
  std::uint64_t clocks = 1;
  for (std::size_t i = 0; i < p.msg.count; ++i)
    clocks += 10 + 9ull * p.msg.segments[i].bytes;
  const std::uint64_t period = (1'000'000'000ull + hz - 1) / hz;
  deadline_ = clock_->now() + time::nanoseconds(static_cast<std::int64_t>(2 * clocks * period)) +
              cfg_.stretch_bound + cfg_.slack;
  seg_ = 0;
  at_ = 0;
  chained_ = late_ = false;
  if constexpr (Interrupts)
    wake_ = {};
  start_segment();
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
bool bsc<B, Clock, Depth, Devices, Interrupts, Lines>::step() noexcept {
  if constexpr (!std::is_same_v<Lines, no_lines>)
    if (watch_.waits != watch::none)
      return look_again();
  // A queued segment that DLEN counts has begun; if the status read after that has no
  // DONE, no STOP came before it.
  const bool began = chained_ && !in_time_ && rd(bsc_regs::dlen) != 0;
  std::uint32_t st = rd(bsc_regs::s);
  if ((st & (bsc_regs::s_err | bsc_regs::s_clkt)) != 0)
    return fail(st);
  if (chained_ &&
      (st & (bsc_regs::s_done | bsc_regs::s_ta)) == (bsc_regs::s_done | bsc_regs::s_ta)) {
    // The START was queued while the controller was already sending the STOP: it ended
    // the segment before (DONE), then took the START as a new transfer (TA), which is
    // this segment's. Not to be started again.
    ++missed_restarts_;
    chained_ = false;
    late_ = !cfg_.restart_may_become_stop_start;
    wr(bsc_regs::s, bsc_regs::s_done);
    return true;
  }
  in_time_ = in_time_ || (began && (st & bsc_regs::s_done) == 0);
  std::span<std::byte> buf = active_->buffer.bytes();
  if (!reading()) {
    while (pos_ < seg_len() && (st & bsc_regs::s_txd) != 0) {
      wr(bsc_regs::fifo, static_cast<std::uint32_t>(buf[at_ + pos_]));
      ++pos_;
      st = rd(bsc_regs::s);
    }
    if ((st & (bsc_regs::s_err | bsc_regs::s_clkt)) != 0)
      return fail(st);
    if (pos_ == seg_len() && !last_segment()) {
      // Every byte is in the FIFO: queue the next segment's START once they have all
      // gone to the wire (DLEN counted them all and the FIFO is empty: a DLEN of 0 with
      // bytes still queued is the segment before, its START not yet taken), while the
      // controller is still on the last. A late segment is the transaction's last.
      if (!late_ && (st & bsc_regs::s_done) == 0 && (st & bsc_regs::s_txe) != 0 &&
          rd(bsc_regs::dlen) == 0)
        st = rd(bsc_regs::s); // all on the wire: look again just before queuing
      else if ((st & bsc_regs::s_done) == 0) {
        if constexpr (Interrupts) {
          // DLEN 0 here: the segment before is still on the wire, all of this one to go.
          const time::instant seen = clock_->now();
          const std::uint32_t left = rd(bsc_regs::dlen);
          wake_for_restart(seen, left != 0 ? left : seg_len());
        }
        return check_deadline();
      }
      if ((st & (bsc_regs::s_err | bsc_regs::s_clkt)) != 0)
        return fail(st);
      if ((st & bsc_regs::s_done) != 0) {
        if (late_) // what was sent as a new transfer has ended
          return missed(at_);
        ++missed_restarts_; // it sent STOP: what follows would be a new transfer
        if (!cfg_.restart_may_become_stop_start)
          return missed(at_ + seg_len());
        wr(bsc_regs::s, bsc_regs::s_done);
        next_segment(false);
      } else {
        next_segment(true);
      }
      return true; // poll() steps again: the next segment's bytes go in now
    }
  } else {
    drain(buf);
  }
  st = rd(bsc_regs::s);
  if ((st & (bsc_regs::s_err | bsc_regs::s_clkt)) != 0)
    return fail(st);
  if ((st & bsc_regs::s_done) != 0) {
    if (reading())
      drain(buf);
    // Done means every byte went: none left in the FIFO either way.
    const std::uint32_t now_st = rd(bsc_regs::s);
    const bool rest = reading() ? (now_st & bsc_regs::s_rxd) != 0 : (now_st & bsc_regs::s_txe) == 0;
    if (pos_ == seg_len() && last_segment() && !rest) {
      if (late_)
        return missed(at_);
      if (chained_ && !in_time_ && !cfg_.restart_may_become_stop_start) {
        ++missed_restarts_; // or not: no poll saw which
        return missed(at_);
      }
      stop_controller();
      return !quiet_or_wait(watch::after_stop) || complete(at_ + pos_, i2c::error{});
    }
    // The controller finished before every byte moved (or left bytes behind).
    const std::uint32_t moved = at_ + pos_ - (reading() ? 0u : unsent());
    stop_controller();
    return complete(moved, i2c::error::fault);
  }
  return check_deadline();
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
bool bsc<B, Clock, Depth, Devices, Interrupts, Lines>::missed(std::uint32_t moved) noexcept {
  stop_controller();
  return complete(moved, i2c::error::late);
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
bool bsc<B, Clock, Depth, Devices, Interrupts, Lines>::check_deadline() noexcept {
  if (clock_->now() < deadline_)
    return false;
  ++timeouts_;
  if (reading())
    drain(active_->buffer.bytes());
  const std::uint32_t moved = at_ + (reading() ? pos_ : 0u); // writes: a lower bound
  stop_controller();
  return complete(moved, i2c::error::timeout);
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
std::uint32_t bsc<B, Clock, Depth, Devices, Interrupts, Lines>::unsent() noexcept {
  const std::uint32_t left = rd(bsc_regs::dlen);
  const std::uint32_t loaded = seg_len() - (left < seg_len() ? left : seg_len());
  return pos_ > loaded ? pos_ - loaded : 0;
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
void bsc<B, Clock, Depth, Devices, Interrupts, Lines>::drain(std::span<std::byte> buf) noexcept {
  while (pos_ < seg_len() && (rd(bsc_regs::s) & bsc_regs::s_rxd) != 0) {
    buf[at_ + pos_] = static_cast<std::byte>(rd(bsc_regs::fifo) & 0xffu);
    ++pos_;
  }
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
void bsc<B, Clock, Depth, Devices, Interrupts, Lines>::next_segment(bool chained) noexcept {
  at_ += seg_len();
  ++seg_;
  chained_ = chained;
  in_time_ = false;
  start_segment();
  if constexpr (Interrupts) {
    // Nothing polls again before a short segment's end. The one before ended half a byte
    // or more after wake_.at (wake_for_restart): the START was in time if this is sooner.
    in_time_ = wake_.at != time::instant::max() && clock_->now() - half_clocks(9) < wake_.at;
    wake_ = {};
  }
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
bool bsc<B, Clock, Depth, Devices, Interrupts, Lines>::fail(std::uint32_t st) noexcept {
  if (reading())
    drain(active_->buffer.bytes());
  const std::uint32_t left = rd(bsc_regs::dlen);
  const bool txe = (rd(bsc_regs::s) & bsc_regs::s_txe) != 0;
  const bool clkt = (st & bsc_regs::s_clkt) != 0;
  // A segment queued behind another began when DLEN counts it (not 0), or it moved a
  // byte; otherwise the failure was in the last byte of the segment before it.
  const bool began =
      !chained_ || left != 0 || (reading() ? pos_ != 0 : pos_ == seg_len() && pos_ != 0 && txe);
  const std::uint32_t taken = seg_len() - (left < seg_len() ? left : seg_len());
  stop_controller();
  if (!began)
    return complete(at_ - 1, clkt ? i2c::error::clock_stretch_timeout : i2c::error::nack_data);
  if (clkt) // the stretch came before the byte left the FIFO
    return complete(at_ + (reading() ? pos_ : taken), i2c::error::clock_stretch_timeout);
  const std::uint32_t moved = reading() ? pos_ : taken;
  if (moved == 0) // no byte of this segment: its address
    return complete(at_, i2c::error::nack_address);
  if (reading()) // a target does not refuse a byte it sends
    return complete(at_ + moved, i2c::error::fault);
  return complete(at_ + moved - 1, i2c::error::nack_data); // the byte taken last
}

template <regs::bus B, time::clock Clock, std::size_t Depth, std::size_t Devices, bool Interrupts,
          class Lines>
bool bsc<B, Clock, Depth, Devices, Interrupts, Lines>::complete(std::uint32_t transferred,
                                                                i2c::error e) noexcept {
  slot* s = std::exchange(active_, nullptr);
  s->payload.transferred = transferred;
  q_.complete(active_id_, e == i2c::error{} ? 0 : -static_cast<std::int64_t>(e));
  return true;
}

} // namespace vtr::bcm2835
