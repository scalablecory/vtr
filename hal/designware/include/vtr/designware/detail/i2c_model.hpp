// The bodies of testing/i2c_model.hpp's register model: register access and the bus. The
// behaviour they model is that header's comment. Included only by it.
#pragma once

namespace vtr::designware::testing {

// --- register access ------------------------------------------------------------------------

inline std::uint32_t i2c_model::read(std::uint32_t off) noexcept {
  using namespace i2c_regs;
  if (gone)
    return 0xffff'ffffu;
  std::uint32_t result = 0;
  switch (off) {
  case i2c_regs::con:
    return con;
  case i2c_regs::tar:
    return tar;
  case data_cmd:
    if (rx_.count == 0) {
      ++rx_under;
      latched_ |= 1u; // RX_UNDER
      return 0;
    }
    result = rx_.pop();
    kick();
    update_irq();
    return result;
  case ss_scl_hcnt:
    return ss_hcnt;
  case ss_scl_lcnt:
    return ss_lcnt;
  case fs_scl_hcnt:
    return fs_hcnt;
  case fs_scl_lcnt:
    return fs_lcnt;
  case intr_stat:
    return raw() & intr_mask;
  case i2c_regs::intr_mask:
    return intr_mask;
  case raw_intr_stat:
    return raw();
  case i2c_regs::rx_tl:
    return rx_tl;
  case i2c_regs::tx_tl:
    return tx_tl;
  case clr_intr:
    result = (raw() & 0x7fffu) != 0 ? 1u : 0u;
    latched_ = 0;
    held_ = false;
    abrt_source_ = 0;
    kick();
    update_irq();
    return result;
  case clr_tx_abrt:
    result = (latched_ & intr_tx_abrt) != 0 ? 1u : 0u;
    latched_ &= ~intr_tx_abrt;
    held_ = false;
    abrt_source_ = 0;
    kick();
    update_irq();
    return result;
  case clr_stop_det:
    result = (latched_ & intr_stop_det) != 0 ? 1u : 0u;
    latched_ &= ~intr_stop_det;
    update_irq();
    return result;
  case enable:
    return (en_ ? enable_enable : 0u) | (abort_req_ ? enable_abort : 0u);
  case status:
    return (active_ || busy_ ? 1u : 0u) | (tx_.count < o_.depth ? 2u : 0u) |
           (tx_.count == 0 ? 4u : 0u) | (rx_.count != 0 ? 8u : 0u) |
           (rx_.count == o_.depth ? 16u : 0u) | (active_ || busy_ ? 32u : 0u);
  case txflr:
    return tx_.count;
  case rxflr:
    return rx_.count;
  case i2c_regs::sda_hold:
    return sda_hold;
  case tx_abrt_source:
    return abrt_source_;
  case enable_status:
    return en_status_ ? 1u : 0u;
  case fs_spklen:
    return spklen;
  case comp_param_1:
    return o_.tells_depth ? (o_.depth - 1) << 16 | (o_.depth - 1) << 8 | 0x2u << 2 | 0x2u : 0;
  case comp_version:
    return 0x3230'322au; // "202*"
  case comp_type:
    return o_.comp_type;
  default:
    ++unknown;
    return 0;
  }
}

inline void i2c_model::write(std::uint32_t off, std::uint32_t value) noexcept {
  using namespace i2c_regs;
  if (gone)
    return;
  // Registers writable only while the block is disabled.
  auto config = [&](std::uint32_t& r, std::uint32_t mask) {
    ++config_writes;
    if (en_status_)
      ++config_live;
    else
      r = value & mask;
  };
  switch (off) {
  case i2c_regs::con:
    config(con, 0x3ff);
    break;
  case i2c_regs::tar:
    config(tar, 0x3ff);
    break;
  case ss_scl_hcnt:
    config(ss_hcnt, 0xffff);
    break;
  case ss_scl_lcnt:
    config(ss_lcnt, 0xffff);
    break;
  case fs_scl_hcnt:
    config(fs_hcnt, 0xffff);
    break;
  case fs_scl_lcnt:
    config(fs_lcnt, 0xffff);
    break;
  case fs_spklen:
    config(spklen, 0xff);
    break;
  case i2c_regs::sda_hold:
    config(sda_hold, 0xff'ffff);
    break;
  case i2c_regs::intr_mask:
    intr_mask = value & 0x1fffu;
    break;
  case i2c_regs::rx_tl:
    rx_tl = value & 0xffu;
    break;
  case i2c_regs::tx_tl:
    tx_tl = value & 0xffu;
    break;
  case data_cmd:
    if (!en_status_) {
      ++lost_cmds;
    } else if (held_) {
      // Flushed: the abort holds the FIFO empty until IC_CLR_TX_ABRT, and counts the command.
      const std::uint32_t n = (abrt_source_ >> abrt_flush_shift) + 1;
      abrt_source_ = (abrt_source_ & ((1u << abrt_flush_shift) - 1)) | (n > 0x1ffu ? 0x1ffu : n)
                                                                           << abrt_flush_shift;
    } else if (tx_.count >= o_.depth) {
      ++tx_over;
      latched_ |= 1u << 3;
    } else {
      tx_.push(value & 0x7ffu);
      if (tx_.count > max_tx_level)
        max_tx_level = tx_.count;
    }
    kick();
    break;
  case enable:
    if ((value & enable_abort) != 0 && en_status_ && !stalled_)
      abort_req_ = true;
    en_ = (value & enable_enable) != 0;
    if (en_ && !en_status_) {
      en_status_ = true;
      first_ = true;
    } else if (!en_ && en_status_) {
      disable_req_ = true;
    }
    kick();
    break;
  default:
    ++unknown;
    break;
  }
  update_irq();
}

// --- the bus --------------------------------------------------------------------------------

inline void i2c_model::disable_now() noexcept {
  send_stop();
  tx_.clear();
  rx_.clear();
  en_status_ = false;
  disable_req_ = abort_req_ = held_ = stalled_ = false;
  busy_ = false;
}

inline void i2c_model::abort(std::uint32_t cause, bool stop) noexcept {
  ++aborts;
  abrt_source_ = cause | tx_.count << i2c_regs::abrt_flush_shift;
  tx_.clear();
  held_ = true;
  latched_ |= i2c_regs::intr_tx_abrt;
  busy_ = false;
  abort_req_ = false;
  first_ = true;
  if (stop) {
    send_stop();
  } else { // arbitration: the winner ends the target's transaction
    if (active_ && target_ != nullptr && target_started_)
      target_->stop();
    active_ = target_started_ = false;
  }
}

// Starts the next byte when one can start now.
inline void i2c_model::kick() noexcept {
  using namespace i2c_regs;
  if (!en_status_ || busy_)
    return;
  if (disable_req_ && !(scl_stuck && active_)) { // a STOP needs SCL
    disable_now();
    update_irq();
    return;
  }
  if (stalled_ || scl_stuck)
    return;
  if (abort_req_) {
    abort(abrt_user_abrt, true);
    update_irq();
    return;
  }
  if (held_ || tx_.count == 0)
    return;
  const std::uint32_t cmd = tx_.at(0);
  const bool read = (cmd & cmd_read) != 0;
  if (read && rx_.count >= o_.depth)
    return; // RX_FIFO_FULL_HLD_CTRL: the bus waits for room
  const bool start = !active_ || (cmd & cmd_restart) != 0 || read != read_dir_;
  if (!active_ && first_) {
    if (stall_next) {
      stall_next = false;
      stalled_ = true;
      return;
    }
    lose_now_ = lose_at;
    stretch_now_ = stretch_at;
    lose_at = stretch_at = -1;
    data_index_ = 0;
    first_ = false;
  }
  if (!active_ && sda_low()) { // SDA held low at the START: lost on the address
    (void)tx_.pop();
    abort(abrt_arb_lost, false);
    update_irq();
    return;
  }
  (void)tx_.pop();
  cmd_ = cmd;
  byte_start_ = start;
  read_dir_ = read;
  busy_ = true;
  const std::int64_t period = (1'000'000'000ll + hz() - 1) / hz();
  const std::int64_t ns = 9 * period + (start ? 10 * period : 0);
  i2c::sim::target* device = find(tar & 0x7fu);
  std::int64_t extra = device != nullptr ? device->stretch_ns() : 0;
  // A stretch before data byte k follows the acknowledge of byte k - 1 (of the address for
  // byte 0).
  if (stretch_now_ >= 0 &&
      data_index_ == static_cast<std::uint32_t>(stretch_now_ == 0 ? 0 : stretch_now_ - 1)) {
    extra += stretch.ns;
    stretch_now_ = -1;
  }
  due_ = clock.at + time::nanoseconds(ns + extra);
  stretch_from_ = extra > 0 ? clock.at + time::nanoseconds(ns) : time::instant::max();
  stretch_seen_ = extra <= 0;
}

inline void i2c_model::finish_byte() noexcept {
  using namespace i2c_regs;
  busy_ = false;
  const bool had_stretch = stretch_seen_ && stretch_from_ < due_;
  stretch_from_ = time::instant::max();
  if (had_stretch)
    lines_changed();
  const bool read = (cmd_ & cmd_read) != 0;
  if (byte_start_) {
    const bool lose = lose_now_ == 0 && data_index_ == 0;
    target_ = find(tar & 0x7fu);
    if (lose) {
      lose_now_ = -1;
      abort(abrt_arb_lost, false);
      update_irq();
      return;
    }
    ++starts;
    latched_ |= 1u << 10; // START_DET
    active_ = true;
    target_started_ = target_ != nullptr;
    const bool ack = target_ != nullptr && target_->start(read);
    if (!ack) {
      abort(abrt_7b_addr_noack, true);
      update_irq();
      return;
    }
    if (fail_next) {
      fail_next = false;
      abort(abrt_sbyte_ackdet, true);
      update_irq();
      return;
    }
  }
  if (lose_now_ > 0 && static_cast<std::uint32_t>(lose_now_) == data_index_) {
    lose_now_ = -1;
    abort(abrt_arb_lost, false);
    update_irq();
    return;
  }
  if (read) {
    const bool last =
        (cmd_ & cmd_stop) != 0 ||
        (tx_.count != 0 && ((tx_.at(0) & cmd_read) == 0 || (tx_.at(0) & cmd_restart) != 0));
    const std::uint8_t b = target_->read(last);
    rx_.push(b);
    if (rx_.count > max_rx_level)
      max_rx_level = rx_.count;
  } else if (!target_->write(static_cast<std::uint8_t>(cmd_ & 0xffu))) {
    abort(abrt_txdata_noack, true);
    update_irq();
    return;
  }
  ++data_index_;
  if ((cmd_ & cmd_stop) != 0) {
    send_stop();
    first_ = true;
  }
  update_irq();
}

} // namespace vtr::designware::testing
