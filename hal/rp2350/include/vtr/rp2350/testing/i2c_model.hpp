// A DW_apb_i2c (datasheet 12.2) as a master with 7-bit addressing, and the bus behind it:
// devices with a register pointer (the TMP117's 16-bit registers, the Si5340's 8-bit
// ones), a device that stretches the clock, another master that wins arbitration, a
// device holding SDA low and SCL held low. Not for images.
//
// Time passes on register reads: each read of the block is one tick. A command in the
// TX FIFO (IC_DATA_CMD, 12.2.7) takes one tick, or `stretch_ticks` more while a device
// stretches. A NAK, an arbitration loss or ABORT end the transfer as 12.2.10.4 says:
// TX_ABRT set with its source, the TX FIFO flushed and held flushed until IC_CLR_TX_ABRT
// is read, and a STOP (STOP_DET). With SCL held low nothing moves and ABORT never ends.
//
// Misuse is counted, not obeyed: configuration written while enabled (`config_live`),
// a command written while disabled or to a full FIFO (`lost_cmds`), a read of an empty
// RX FIFO (`rx_under`), a read that did not fit the RX FIFO (`rx_over`).
#pragma once

#include <cstdint>
#include <deque>
#include <utility>
#include <vector>
#include <vtr/rp2350/i2c.hpp>
#include <vtr/rp2350/testing/model_bus.hpp>
#include <vtr/serial_bus/sim.hpp>

namespace vtr::rp2350::testing {

// A device on the model's bus: a register file behind a pointer, or `part`, a chip's own model,
// which then answers in its place.
struct i2c_device {
  std::uint8_t addr = 0;
  unsigned reg_bytes = 1; // bytes per register: 2 for the TMP117, 1 for the Si5340
  std::vector<std::uint8_t> mem = std::vector<std::uint8_t>(512);
  unsigned nak_after = ~0u; // written bytes acknowledged before the device NAKs
  // State of the current transaction.
  unsigned ptr = 0, written = 0;
  bool have_ptr = false;
  serial_bus::sim::i2c_target* part = nullptr; // outlives the model
};

// The I2C block with `devices` on its bus: `s.bus()` and `resets.bus()` are the driver's
// buses, a model_lines its recovery lines.
class i2c_model {
public:
  using sp = space<32>;
  sp s;      // the block's registers
  sp resets; // the RESETS block's
  std::vector<i2c_device> devices;
  unsigned stretch_ticks = 0;      // per byte
  unsigned commands_per_tick = 1;  // more: the CPU stalled while the bus ran on
  unsigned arb_lose_at = ~0u;      // the bus byte (counted from 0) another master wins
  bool scl_stuck = false;          // SCL held low: nothing moves on the bus, ABORT never ends
  unsigned sda_stuck_pulses = 0;   // a device holds SDA low until this many SCL pulses
  unsigned sda_stuck_by_abort = 0; // what an ABORT that finishes leaves in sda_stuck_pulses
  unsigned config_live = 0, lost_cmds = 0, rx_under = 0, rx_over = 0;
  unsigned starts = 0, restarts = 0, stops = 0, block_resets = 0, bus_bytes = 0;
  bool last_read_nakd = false; // the last read byte before a STOP was not acknowledged
  static constexpr unsigned reset_bit_n = 5; // I2C1

  // The recovery lines (the SIO side of GPIO 38 and 39).
  bool pins_gpio = false, scl_pulled = false, sda_pulled = false;
  unsigned to_gpio_calls = 0, scl_pulses = 0, gpio_stops = 0;

  explicit i2c_model(std::vector<i2c_device> devs = {}) : devices(std::move(devs)) {
    namespace r = i2c_regs;
    for (std::uint32_t off : {r::con, r::tar, r::ss_scl_hcnt, r::ss_scl_lcnt, r::fs_scl_hcnt,
                              r::fs_scl_lcnt, r::fs_spklen, r::sda_hold})
      s.add(off, 4, regs::access::rw, 0, &r_tick, &w_cfg, this);
    s.poke(r::con, 0x65);
    s.poke(r::tar, 0x55);
    s.poke(r::fs_spklen, 7);
    s.add(r::intr_mask, 4, regs::access::rw, 0x8ff, &r_tick, nullptr, this);
    s.add(r::data_cmd, 4, regs::access::rw, 0, &r_data, &w_data, this);
    s.add(r::raw_intr_stat, 4, regs::access::ro, 0, &r_raw, nullptr, this);
    s.add(r::clr_intr, 4, regs::access::ro, 0, &r_clr_intr, nullptr, this);
    s.add(r::clr_tx_abrt, 4, regs::access::ro, 0, &r_clr_abrt, nullptr, this);
    s.add(r::clr_stop_det, 4, regs::access::ro, 0, &r_clr_stop, nullptr, this);
    s.add(r::enable, 4, regs::access::rw, 0, &r_enable, &w_enable, this);
    s.add(r::status, 4, regs::access::ro, 0, &r_status, nullptr, this);
    s.add(r::txflr, 4, regs::access::ro, 0, &r_txflr, nullptr, this);
    s.add(r::rxflr, 4, regs::access::ro, 0, &r_rxflr, nullptr, this);
    s.add(r::tx_abrt_source, 4, regs::access::ro, 0, &r_abrt_src, nullptr, this);
    s.add(r::enable_status, 4, regs::access::ro, 0, &r_en_status, nullptr, this);
    resets.add(resets_regs::reset::offset, 4, regs::access::rw, 0, nullptr, &w_reset, this);
    resets.add(resets_regs::reset_done::offset, 4, regs::access::ro, 0, &r_reset_done, nullptr,
               this);
  }
  i2c_model(const i2c_model&) = delete;
  i2c_model& operator=(const i2c_model&) = delete;

  i2c_device* find(std::uint8_t address) noexcept {
    for (auto& d : devices)
      if (d.addr == address)
        return &d;
    return nullptr;
  }
  [[nodiscard]] bool enabled() const noexcept { return enabled_; }
  // The block enabled mid-transfer when SCL is held low.
  void hold_bus() noexcept {
    enabled_ = true;
    active_ = true;
    scl_stuck = true;
    s.poke(i2c_regs::enable, i2c_regs::enable_enable);
  }
  [[nodiscard]] std::size_t tx_size() const noexcept { return tx_.size(); }

  // The bus lines as the pins read them.
  [[nodiscard]] bool scl_level() const noexcept { return !scl_stuck && !scl_pulled; }
  [[nodiscard]] bool sda_level() const noexcept { return sda_stuck_pulses == 0 && !sda_pulled; }
  void pull_scl(bool on) noexcept {
    if (!pins_gpio)
      return;
    const bool was = scl_level();
    scl_pulled = on;
    if (!was && scl_level()) { // a rising edge: one clock for the device holding SDA
      ++scl_pulses;
      if (sda_stuck_pulses > 0 && sda_stuck_pulses < 100)
        --sda_stuck_pulses;
    }
  }
  void pull_sda(bool on) noexcept {
    if (!pins_gpio)
      return;
    const bool was = sda_level();
    sda_pulled = on;
    if (!was && sda_level() && scl_level())
      ++gpio_stops;
  }

private:
  static i2c_model& self(void* c) noexcept { return *static_cast<i2c_model*>(c); }

  void tick() noexcept {
    for (unsigned i = 0; i < commands_per_tick; ++i)
      tick1();
  }
  void tick1() noexcept {
    if (!enabled_ || scl_stuck)
      return;
    if (abort_req_) {
      if (stretch_left_ > 0) {
        --stretch_left_;
        return;
      }
      abort(i2c_regs::abrt_user_abrt);
      sda_stuck_pulses += sda_stuck_by_abort;
      abort_req_ = false;
      s.poke(i2c_regs::enable, s.peek(i2c_regs::enable) & ~std::uint64_t{i2c_regs::enable_abort});
      return;
    }
    if (tx_.empty())
      return;
    if (stretch_left_ > 0) {
      --stretch_left_;
      return;
    }
    const std::uint32_t cmd = tx_.front();
    tx_.pop_front();
    step(cmd);
    if (!tx_.empty() || active_)
      stretch_left_ = stretch_ticks;
  }

  void step(std::uint32_t cmd) noexcept {
    namespace r = i2c_regs;
    const bool read = (cmd & r::cmd_read) != 0;
    if (sda_stuck_pulses > 0) { // the master sees SDA low where it drives it high
      abort(r::abrt_arb_lost, false);
      return;
    }
    if (!active_ || read != reading_ || (cmd & r::cmd_restart)) {
      if (active_)
        ++restarts;
      else
        ++starts;
      active_ = true;
      reading_ = read;
      if (bus_bytes++ == arb_lose_at) {
        abort(r::abrt_arb_lost, false);
        return;
      }
      dev_ = find(static_cast<std::uint8_t>(tar_ & 0x7f));
      if (dev_ == nullptr) {
        abort(r::abrt_7b_addr_noack);
        return;
      }
      dev_->have_ptr = false;
      dev_->written = 0;
      if (dev_->part != nullptr && !dev_->part->start(read)) {
        abort(r::abrt_7b_addr_noack);
        return;
      }
    }
    if (bus_bytes++ == arb_lose_at) {
      abort(r::abrt_arb_lost, false);
      return;
    }
    if (read) {
      const std::uint8_t v =
          dev_->part != nullptr ? dev_->part->read() : dev_->mem[dev_->ptr % dev_->mem.size()];
      ++dev_->ptr;
      if (rx_.size() >= r::fifo_depth)
        ++rx_over;
      else
        rx_.push_back(v);
      last_read_nakd = (cmd & r::cmd_stop) != 0;
    } else {
      const std::uint8_t v = static_cast<std::uint8_t>(cmd);
      if (dev_->written >= dev_->nak_after || (dev_->part != nullptr && !dev_->part->write(v))) {
        abort(r::abrt_txdata_noack);
        return;
      }
      ++dev_->written;
      if (!dev_->have_ptr) {
        dev_->ptr = v * dev_->reg_bytes;
        dev_->have_ptr = true;
      } else {
        dev_->mem[dev_->ptr % dev_->mem.size()] = v;
        ++dev_->ptr;
      }
    }
    if (cmd & r::cmd_stop)
      stop();
  }
  void stop() noexcept {
    if (active_)
      let_go();
    active_ = false;
    ++stops;
    raw_ |= i2c_regs::intr_stop_det;
  }
  // The transfer of the addressed device is over.
  void let_go() noexcept {
    if (dev_ != nullptr && dev_->part != nullptr)
      dev_->part->stop();
    dev_ = nullptr;
  }
  // 12.2.10.4: TX_ABRT with its source, the TX FIFO flushed and held so, and a STOP
  // (not by a master that lost arbitration: the winner owns the bus).
  void abort(std::uint32_t source, bool send_stop = true) noexcept {
    abrt_src_ |= source;
    raw_ |= i2c_regs::intr_tx_abrt;
    tx_.clear();
    stretch_left_ = 0;
    if (send_stop && active_)
      stop();
    else if (active_)
      let_go();
    active_ = false;
  }

  static std::uint64_t r_tick(void* c, sp::slot& sl) noexcept {
    self(c).tick();
    return sl.value;
  }
  // Writes succeed only with the block disabled (Table 1109 and the others).
  static void w_cfg(void* c, sp::slot&, std::uint64_t) noexcept {
    auto& m = self(c);
    if (m.enabled_ || (m.scl_stuck && m.active_)) // IC_ENABLE_STATUS.IC_EN
      ++m.config_live;
    else
      m.tar_ = static_cast<std::uint32_t>(m.s.peek(i2c_regs::tar));
  }
  static std::uint64_t r_data(void* c, sp::slot&) noexcept {
    auto& m = self(c);
    m.tick();
    if (m.rx_.empty()) {
      ++m.rx_under;
      return 0;
    }
    const std::uint8_t v = m.rx_.front();
    m.rx_.pop_front();
    return v;
  }
  static void w_data(void* c, sp::slot&, std::uint64_t v) noexcept {
    auto& m = self(c);
    if (!m.enabled_ || m.tx_.size() >= i2c_regs::fifo_depth || (m.raw_ & i2c_regs::intr_tx_abrt)) {
      ++m.lost_cmds;
      return;
    }
    m.tx_.push_back(static_cast<std::uint32_t>(v) & 0x7ff);
  }
  static std::uint64_t r_raw(void* c, sp::slot&) noexcept {
    auto& m = self(c);
    m.tick();
    return m.raw_;
  }
  static std::uint64_t r_clr_intr(void* c, sp::slot&) noexcept {
    auto& m = self(c);
    m.tick();
    m.raw_ = 0;
    m.abrt_src_ = 0;
    return 0;
  }
  static std::uint64_t r_clr_abrt(void* c, sp::slot&) noexcept {
    auto& m = self(c);
    m.raw_ &= ~i2c_regs::intr_tx_abrt;
    m.abrt_src_ = 0;
    return 0;
  }
  static std::uint64_t r_clr_stop(void* c, sp::slot&) noexcept {
    self(c).raw_ &= ~i2c_regs::intr_stop_det;
    return 0;
  }
  static std::uint64_t r_enable(void* c, sp::slot& sl) noexcept {
    self(c).tick();
    return sl.value;
  }
  static void w_enable(void* c, sp::slot& sl, std::uint64_t) noexcept {
    auto& m = self(c);
    const bool en = (sl.value & i2c_regs::enable_enable) != 0;
    if (!en) { // 12.2.10.3: the FIFOs are flushed; a transfer in progress ends with a STOP
      m.tx_.clear();
      m.rx_.clear();
      if (m.active_ && !m.scl_stuck)
        m.stop();
      if (!m.scl_stuck)
        m.active_ = false;
      m.abort_req_ = false;
      m.raw_ = 0; // IC_ENABLE=0 clears the interrupt status
    }
    m.enabled_ = en;
    if (en && (sl.value & i2c_regs::enable_abort))
      m.abort_req_ = true;
  }
  static std::uint64_t r_status(void* c, sp::slot&) noexcept {
    auto& m = self(c);
    m.tick();
    return (m.active_ ? 1u : 0u) | (m.tx_.size() < i2c_regs::fifo_depth ? 2u : 0u) |
           (m.tx_.empty() ? 4u : 0u) | (m.rx_.empty() ? 0u : 8u);
  }
  static std::uint64_t r_txflr(void* c, sp::slot&) noexcept { return self(c).tx_.size(); }
  static std::uint64_t r_rxflr(void* c, sp::slot&) noexcept { return self(c).rx_.size(); }
  static std::uint64_t r_abrt_src(void* c, sp::slot&) noexcept { return self(c).abrt_src_; }
  // With SCL held low a transfer in progress never ends, and the block never disables.
  static std::uint64_t r_en_status(void* c, sp::slot&) noexcept {
    auto& m = self(c);
    m.tick();
    return (m.enabled_ || (m.scl_stuck && m.active_)) ? 1u : 0u;
  }
  static void w_reset(void* c, sp::slot& sl, std::uint64_t) noexcept {
    auto& m = self(c);
    if (((sl.value >> reset_bit_n) & 1u) == 0)
      return;
    ++m.block_resets;
    m.tx_.clear();
    m.rx_.clear();
    m.enabled_ = m.active_ = m.abort_req_ = false;
    m.raw_ = m.abrt_src_ = 0;
    m.stretch_left_ = 0;
    m.s.poke(i2c_regs::enable, 0);
    m.s.poke(i2c_regs::con, 0x65);
    m.s.poke(i2c_regs::tar, 0x55);
    m.tar_ = 0x55;
  }
  static std::uint64_t r_reset_done(void* c, sp::slot&) noexcept {
    return ~self(c).resets.peek(resets_regs::reset::offset) & 0x1fffffffu;
  }

  std::deque<std::uint32_t> tx_;
  std::deque<std::uint8_t> rx_;
  std::uint32_t raw_ = 0, abrt_src_ = 0, tar_ = 0x55;
  unsigned stretch_left_ = 0;
  bool enabled_ = false, active_ = false, reading_ = false, abort_req_ = false;
  i2c_device* dev_ = nullptr;
};

// The recovery lines over the model.
struct model_lines {
  i2c_model* m;
  void to_gpio() noexcept {
    m->pins_gpio = true;
    ++m->to_gpio_calls;
    m->scl_pulled = m->sda_pulled = false;
  }
  void to_i2c() noexcept {
    m->scl_pulled = m->sda_pulled = false;
    m->pins_gpio = false;
  }
  void pull_scl(bool on) noexcept { m->pull_scl(on); }
  void pull_sda(bool on) noexcept { m->pull_sda(on); }
  [[nodiscard]] bool scl() noexcept { return m->scl_level(); }
  [[nodiscard]] bool sda() noexcept { return m->sda_level(); }
};

// A delay that does not wait: it adds the microseconds asked for to `*us`.
struct count_delay {
  std::uint64_t* us;
  void wait_us(std::uint32_t wait) noexcept { *us += wait; }
};

} // namespace vtr::rp2350::testing
