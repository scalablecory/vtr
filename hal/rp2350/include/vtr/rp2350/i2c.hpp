// I2C0 and I2C1, Synopsys DW_apb_i2c blocks (datasheet 12.2), as a master with 7-bit
// addresses: serial_bus::i2c_controller (serial.hpp) for the HAT's three TMP117s and the
// Si5340 on I2C1 (GPIO 38 SDA, 39 SCL).
//
// write_read queues the transaction as IC_DATA_CMD commands (12.2.7): the write bytes,
// then the reads with RESTART on the first and STOP on the last (the block NAKs the last
// read byte before a STOP), keeping at most 16 reads outstanding so the RX FIFO cannot
// overflow. An abort (TX_ABRT, 12.2.10.4) is mapped by IC_TX_ABRT_SOURCE: the address not
// acknowledged, a data byte not acknowledged, arbitration lost.
//
// Bounds: a transaction that makes no progress for max_polls status reads (a device
// stretching the clock past that, or SCL held low) is aborted with ABORT; an abort that
// does not finish (SCL stuck: no STOP can be sent) resets the block through RESETS.
// After an arbitration loss or a timeout the bus is checked and recovered (12.2.13): the
// RP2350's DW_apb_i2c has no SDA-stuck recovery bit, so the pins are switched to SIO and
// up to nine SCL pulses are clocked by hand until the device holding SDA lets go, then a
// STOP. SCL held low cannot be recovered (12.2.13.2): reported as arbitration.
#pragma once

#include <concepts>
#include <cstdint>
#include <span>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/rp2350.hpp>
#include <vtr/rp2350/serial.hpp>

namespace vtr::rp2350 {

namespace i2c_regs { // Table 1108
inline constexpr std::uint32_t con = 0x00, tar = 0x04, data_cmd = 0x10, ss_scl_hcnt = 0x14,
                               ss_scl_lcnt = 0x18, fs_scl_hcnt = 0x1c, fs_scl_lcnt = 0x20,
                               intr_mask = 0x30, raw_intr_stat = 0x34, clr_intr = 0x40,
                               clr_tx_abrt = 0x54, clr_stop_det = 0x60, enable = 0x6c,
                               status = 0x70, txflr = 0x74, rxflr = 0x78, sda_hold = 0x7c,
                               tx_abrt_source = 0x80, enable_status = 0x9c, fs_spklen = 0xa0;
// IC_CON (Table 1109): master, speed 2:1 (1 standard, 2 fast and fast plus), RESTART
// enabled, slave disabled, TX_EMPTY_CTRL.
inline constexpr std::uint32_t con_master = 1u << 0, con_speed_shift = 1, con_restart_en = 1u << 5,
                               con_slave_disable = 1u << 6, con_tx_empty_ctrl = 1u << 8;
// IC_DATA_CMD (Table 1112).
inline constexpr std::uint32_t cmd_read = 1u << 8, cmd_stop = 1u << 9, cmd_restart = 1u << 10;
// IC_RAW_INTR_STAT (Table 1119).
inline constexpr std::uint32_t intr_tx_abrt = 1u << 6, intr_stop_det = 1u << 9;
// IC_ENABLE (Table 1133), IC_ENABLE_STATUS (Table 1145).
inline constexpr std::uint32_t enable_enable = 1u << 0, enable_abort = 1u << 1;
// IC_TX_ABRT_SOURCE (Table 1138).
inline constexpr std::uint32_t abrt_7b_addr_noack = 1u << 0, abrt_txdata_noack = 1u << 3,
                               abrt_arb_lost = 1u << 12, abrt_user_abrt = 1u << 16;
inline constexpr unsigned fifo_depth = 16;
} // namespace i2c_regs

// SCL counts for a bus rate (12.2.14): the low period is LCNT + 1 ic_clk cycles and the
// high period HCNT + SPKLEN + 7 (12.2.14.1); the I2C specification's minimum low and high
// times of the mode hold, SPKLEN suppresses 50 ns spikes, and the data hold is 300 ns.
struct i2c_timing {
  bool ok = false;
  bool fast = false; // SPEED 2 (fast, fast plus) or 1 (standard)
  std::uint16_t hcnt = 0, lcnt = 0;
  std::uint8_t spklen = 0;
  std::uint16_t sda_hold = 0;
  std::uint32_t hz = 0; // the rate the counts give, at or below the request
};
constexpr i2c_timing i2c_timing_for(std::uint32_t clk_hz, std::uint32_t baud) noexcept {
  i2c_timing t;
  if (clk_hz == 0 || baud == 0 || baud > 1'000'000)
    return t;
  auto cycles_ns = [&](std::uint64_t ns) {
    return (std::uint64_t{clk_hz} * ns + 999'999'999) / 1'000'000'000;
  };
  // Minimum tLOW and tHIGH (ns) by mode: standard, fast, fast plus.
  const bool fast = baud > 100'000;
  const std::uint64_t min_low = baud <= 100'000 ? 4'700 : baud <= 400'000 ? 1'300 : 500;
  const std::uint64_t min_high = baud <= 100'000 ? 4'000 : baud <= 400'000 ? 600 : 260;
  std::uint64_t spk = cycles_ns(50);
  if (spk < 1)
    spk = 1;
  const std::uint64_t period = (clk_hz + baud - 1) / baud;
  std::uint64_t low = (period * 3 + 4) / 5;
  std::uint64_t high = period - low;
  if (low < cycles_ns(min_low))
    low = cycles_ns(min_low);
  if (high < cycles_ns(min_high))
    high = cycles_ns(min_high);
  // LCNT > SPKLEN + 7 and HCNT > SPKLEN + 5.
  if (low < spk + 9)
    low = spk + 9;
  if (high < 2 * spk + 13)
    high = 2 * spk + 13;
  const std::uint64_t lcnt = low - 1, hcnt = high - spk - 7;
  if (spk > 255 || lcnt > 0xffff || hcnt > 0xffff)
    return t;
  // IC_SDA_TX_HOLD may not pass LCNT - 2 (Table 1137): 300 ns is under the low period
  // less two cycles at every rate up to 1 MHz (the test checks it across clocks).
  const std::uint64_t hold = cycles_ns(300);
  t.ok = true;
  t.fast = fast;
  t.hcnt = static_cast<std::uint16_t>(hcnt);
  t.lcnt = static_cast<std::uint16_t>(lcnt);
  t.spklen = static_cast<std::uint8_t>(spk);
  t.sda_hold = static_cast<std::uint16_t>(hold);
  t.hz = static_cast<std::uint32_t>(clk_hz / (low + high));
  return t;
}

// The bus lines for recovery, open drain: `to_gpio` hands both pins to SIO released (the
// pull-ups hold them high), `to_i2c` hands them back to the I2C block; `pull_*(true)`
// pulls a line low, `pull_*(false)` releases it; `scl()` and `sda()` read the lines.
template <class L>
concept i2c_lines = requires(L& l, bool on) {
  { l.to_gpio() } noexcept;
  { l.to_i2c() } noexcept;
  { l.pull_scl(on) } noexcept;
  { l.pull_sda(on) } noexcept;
  { l.scl() } noexcept -> std::same_as<bool>;
  { l.sda() } noexcept -> std::same_as<bool>;
};

// The lines on two GPIOs: SIO with the level low and only the output enable switched.
template <regs::bus GB>
class gpio_i2c_lines {
public:
  gpio_i2c_lines(gpio<GB>& g, std::uint8_t sda, std::uint8_t scl) noexcept
      : g_(&g), sda_(sda), scl_(scl) {}
  void to_gpio() noexcept {
    pad_config pad; // output allowed at the pad: the SIO output enable alone pulls low
    pad.pull_mode = pull::up;
    for (std::uint8_t p : {sda_, scl_}) {
      g_->output_enable(p, false);
      g_->write(p, false);
      (void)g_->configure(p, function::sio, pad);
    }
  }
  void to_i2c() noexcept {
    pad_config pad;
    pad.pull_mode = pull::up;
    for (std::uint8_t p : {sda_, scl_})
      (void)g_->configure(p, function::i2c, pad);
  }
  void pull_scl(bool on) noexcept { g_->output_enable(scl_, on); }
  void pull_sda(bool on) noexcept { g_->output_enable(sda_, on); }
  [[nodiscard]] bool scl() noexcept { return g_->read(scl_); }
  [[nodiscard]] bool sda() noexcept { return g_->read(sda_); }

private:
  gpio<GB>* g_;
  std::uint8_t sda_, scl_;
};

template <regs::bus B, i2c_lines Lines, serial_bus::delay Delay>
class i2c_master {
public:
  // `clk_hz` is clk_sys (ic_clk); `resets_bus` and `which` (i2c0 or i2c1) reset the block
  // when an abort cannot finish.
  i2c_master(B bus, B resets_bus, block_reset which, Lines lines, Delay delay, std::uint32_t clk_hz,
             std::uint32_t baud) noexcept
      : r_(bus), resets_(resets_bus), block_(which), lines_(lines), delay_(delay), clk_hz_(clk_hz),
        baud_(baud) {}

  // The block disabled and programmed as a master at the rate; the pins handed to it.
  // False if no counts reach the rate from this clock or the block does not disable.
  bool open() noexcept {
    const i2c_timing t = i2c_timing_for(clk_hz_, baud_);
    if (!t.ok || !disable())
      return false;
    using namespace i2c_regs;
    auto& b = r_.bus();
    b.template write<std::uint32_t>(con, con_master | (t.fast ? 2u : 1u) << con_speed_shift |
                                             con_restart_en | con_slave_disable |
                                             con_tx_empty_ctrl);
    b.template write<std::uint32_t>(t.fast ? fs_scl_hcnt : ss_scl_hcnt, t.hcnt);
    b.template write<std::uint32_t>(t.fast ? fs_scl_lcnt : ss_scl_lcnt, t.lcnt);
    b.template write<std::uint32_t>(fs_spklen, t.spklen);
    b.template write<std::uint32_t>(sda_hold, t.sda_hold);
    b.template write<std::uint32_t>(intr_mask, 0);
    lines_.to_i2c();
    timing_ = t;
    return true;
  }
  // clk_sys changed: reprogram the counts.
  bool set_clock(std::uint32_t clk_hz) noexcept {
    clk_hz_ = clk_hz;
    return open();
  }
  [[nodiscard]] const i2c_timing& timing() const noexcept { return timing_; }

  // serial_bus::i2c_controller. fault: an address past 0x7f, both spans empty (the block
  // cannot send an address alone), or the block not opened.
  bus_result<void> write_read(std::uint8_t addr, std::span<const std::uint8_t> w,
                              std::span<std::uint8_t> r) noexcept {
    using namespace i2c_regs;
    if (addr > 0x7f || (w.empty() && r.empty()) || !timing_.ok)
      return std::unexpected(bus_error::fault);
    auto& b = r_.bus();
    if (!disable())
      return fail_hard();
    b.template write<std::uint32_t>(tar, addr);
    b.template write<std::uint32_t>(enable, enable_enable);
    (void)b.template read<std::uint32_t>(clr_intr); // stale TX_ABRT and STOP_DET
    const std::size_t total = w.size() + r.size();
    std::size_t issued = 0, got = 0;
    unsigned idle = 0;
    for (;;) {
      bool moved = false;
      const std::uint32_t raw = b.template read<std::uint32_t>(raw_intr_stat);
      if (raw & intr_tx_abrt) {
        const std::uint32_t src = b.template read<std::uint32_t>(tx_abrt_source);
        (void)b.template read<std::uint32_t>(clr_tx_abrt);
        if (src & abrt_7b_addr_noack)
          return std::unexpected(bus_error::nak_address);
        if (src & abrt_txdata_noack)
          return std::unexpected(bus_error::nak_data);
        if (src & abrt_arb_lost) {
          (void)recover();
          return std::unexpected(bus_error::arbitration);
        }
        return std::unexpected(bus_error::fault);
      }
      // Reads waiting in the RX FIFO.
      for (std::uint32_t n = b.template read<std::uint32_t>(rxflr); n > 0 && got < r.size(); --n) {
        r[got++] = static_cast<std::uint8_t>(b.template read<std::uint32_t>(data_cmd));
        moved = true;
      }
      // Commands while the TX FIFO has room and the RX FIFO room for every read issued.
      while (issued < total && b.template read<std::uint32_t>(txflr) < fifo_depth) {
        const std::size_t reads_issued = issued > w.size() ? issued - w.size() : 0;
        if (issued >= w.size() && reads_issued - got >= fifo_depth)
          break;
        std::uint32_t cmd;
        if (issued < w.size()) {
          cmd = w[issued];
        } else {
          cmd = cmd_read;
          if (issued == w.size() && !w.empty())
            cmd |= cmd_restart;
        }
        if (issued + 1 == total)
          cmd |= cmd_stop;
        b.template write<std::uint32_t>(data_cmd, cmd);
        ++issued;
        moved = true;
      }
      if (issued == total && got == r.size() && (raw & intr_stop_det)) {
        (void)b.template read<std::uint32_t>(clr_stop_det);
        return {};
      }
      idle = moved ? 0 : idle + 1;
      if (idle > max_polls)
        return give_up();
    }
  }

  // The bus checked and, if a device holds SDA low, freed (12.2.13.1). arbitration: SCL
  // or SDA still low after nine pulses. Leaves the pins with the I2C block.
  bus_result<void> recover() noexcept {
    lines_.to_gpio();
    const std::uint32_t half_us = baud_ >= 100'000 ? 5 : 500'000 / baud_ + 1;
    if (lines_.scl() && lines_.sda()) { // idle (or another master's): leave it alone
      lines_.to_i2c();
      return {};
    }
    bool ok = wait_scl_high(half_us);
    for (unsigned i = 0; ok && i < 9 && !lines_.sda(); ++i) {
      lines_.pull_scl(true);
      delay_.wait_us(half_us);
      lines_.pull_scl(false);
      ok = wait_scl_high(half_us);
    }
    ok = ok && lines_.sda();
    if (ok) { // a STOP: SDA low then released while SCL is high
      lines_.pull_scl(true);
      delay_.wait_us(half_us);
      lines_.pull_sda(true);
      delay_.wait_us(half_us);
      lines_.pull_scl(false);
      ok = wait_scl_high(half_us);
      delay_.wait_us(half_us);
      lines_.pull_sda(false);
      ok = ok && lines_.sda();
    }
    lines_.pull_scl(false);
    lines_.pull_sda(false);
    lines_.to_i2c();
    if (!ok)
      return std::unexpected(bus_error::arbitration);
    return {};
  }

private:
  // Disabled, as IC_ENABLE_STATUS reports (12.2.10.3), within max_polls reads.
  bool disable() noexcept {
    auto& b = r_.bus();
    b.template write<std::uint32_t>(i2c_regs::enable, 0);
    for (unsigned i = 0; i < max_polls; ++i)
      if ((b.template read<std::uint32_t>(i2c_regs::enable_status) & 1u) == 0)
        return true;
    return false;
  }
  // No progress: ABORT (12.2.10.4); an abort that cannot finish resets the block. Then the
  // bus is checked: a stuck line is arbitration, a device that stretched too long timeout.
  bus_result<void> give_up() noexcept {
    auto& b = r_.bus();
    b.template write<std::uint32_t>(i2c_regs::enable,
                                    i2c_regs::enable_enable | i2c_regs::enable_abort);
    bool aborted = false;
    for (unsigned i = 0; i < max_polls && !aborted; ++i)
      aborted = (b.template read<std::uint32_t>(i2c_regs::enable) & i2c_regs::enable_abort) == 0;
    if (aborted) {
      (void)b.template read<std::uint32_t>(i2c_regs::clr_tx_abrt);
      if (disable())
        return std::unexpected(bus_error::timeout);
    }
    return fail_hard();
  }
  bus_result<void> fail_hard() noexcept {
    resets<B> rs(resets_);
    const bool reset_ok = rs.cycle(reset_bit(block_));
    timing_ = {};
    const bool reopened = reset_ok && open();
    if (!recover() || !reopened)
      return std::unexpected(bus_error::arbitration);
    return std::unexpected(bus_error::timeout);
  }
  bool wait_scl_high(std::uint32_t half_us) noexcept {
    for (unsigned i = 0; i < 20; ++i) { // a device may stretch: up to 20 half periods
      if (lines_.scl())
        return true;
      delay_.wait_us(half_us);
    }
    return lines_.scl();
  }

  regs::block<B> r_;
  B resets_;
  block_reset block_;
  Lines lines_;
  Delay delay_;
  std::uint32_t clk_hz_, baud_;
  i2c_timing timing_{};
};

} // namespace vtr::rp2350
