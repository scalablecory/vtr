// Synopsys DW_apb_i2c's register map, its SCL timing and its abort sources, shared by every
// driver of the block: `hal/rp2350`'s synchronous master (RP2350 I2C0 and I2C1) and
// `i2c.hpp`'s decision 0088 controller (RP1's I2C0 to I2C6). Nothing here touches a
// register; it has no dependencies, so a synchronous driver includes it alone.
//
// Source: the block's databook is not public. Its registers are documented, in full, by the
// RP2350 datasheet 12.2 (12.2.17, Table 1108 and the register tables after it), which is
// where every offset and field below comes from; RP1 Peripherals 3.5 says RP1's instances
// are the same IP (v2.02) with 32-entry FIFOs.
//
// The bus-recovery lines (`i2c_lines`) are the open-drain view of SDA and SCL a driver
// clocks a stuck target free with (12.2.13.1: nine SCL pulses, then a STOP).
#pragma once

#include <concepts>
#include <cstdint>

namespace vtr::designware {

namespace i2c_regs { // RP2350 datasheet Table 1108
inline constexpr std::uint32_t con = 0x00, tar = 0x04, data_cmd = 0x10, ss_scl_hcnt = 0x14,
                               ss_scl_lcnt = 0x18, fs_scl_hcnt = 0x1c, fs_scl_lcnt = 0x20,
                               intr_stat = 0x2c, intr_mask = 0x30, raw_intr_stat = 0x34,
                               rx_tl = 0x38, tx_tl = 0x3c, clr_intr = 0x40, clr_tx_abrt = 0x54,
                               clr_stop_det = 0x60, enable = 0x6c, status = 0x70, txflr = 0x74,
                               rxflr = 0x78, sda_hold = 0x7c, tx_abrt_source = 0x80,
                               enable_status = 0x9c, fs_spklen = 0xa0, comp_param_1 = 0xf4,
                               comp_version = 0xf8, comp_type = 0xfc;
// IC_CON (Table 1109): master, speed 2:1 (1 standard, 2 fast and fast plus), RESTART
// enabled, slave disabled, TX_EMPTY_CTRL, RX_FIFO_FULL_HLD_CTRL (the bus held while the RX
// FIFO is full: no read is lost to a late host).
inline constexpr std::uint32_t con_master = 1u << 0, con_speed_shift = 1, con_restart_en = 1u << 5,
                               con_slave_disable = 1u << 6, con_tx_empty_ctrl = 1u << 8,
                               con_rx_fifo_full_hld = 1u << 9;
// IC_DATA_CMD (Table 1112).
inline constexpr std::uint32_t cmd_read = 1u << 8, cmd_stop = 1u << 9, cmd_restart = 1u << 10;
// IC_INTR_STAT, IC_INTR_MASK and IC_RAW_INTR_STAT (Table 1119 and its neighbours): the same
// bits.
inline constexpr std::uint32_t intr_rx_over = 1u << 1, intr_rx_full = 1u << 2,
                               intr_tx_empty = 1u << 4, intr_tx_abrt = 1u << 6,
                               intr_stop_det = 1u << 9;
// IC_ENABLE (Table 1133), IC_ENABLE_STATUS (Table 1145: IC_EN in bit 0).
inline constexpr std::uint32_t enable_enable = 1u << 0, enable_abort = 1u << 1;
// IC_TX_ABRT_SOURCE (Table 1138): the causes, and TX_FLUSH_CNT in 31:23 (the commands the
// abort flushed from the TX FIFO).
inline constexpr std::uint32_t abrt_7b_addr_noack = 1u << 0, abrt_txdata_noack = 1u << 3,
                               abrt_sbyte_ackdet = 1u << 7, abrt_arb_lost = 1u << 12,
                               abrt_user_abrt = 1u << 16, abrt_flush_shift = 23;
// IC_COMP_TYPE's reset value (12.2.17): "DW" and the component number.
inline constexpr std::uint32_t comp_type_value = 0x4457'0140;
} // namespace i2c_regs

// SCL counts for a bus rate (RP2350 12.2.14): the low period is LCNT + 1 ic_clk cycles and
// the high period HCNT + SPKLEN + 7 (12.2.14.1); the I2C specification's minimum low and high
// times of the mode hold, SPKLEN suppresses 50 ns spikes, and the data hold is 300 ns.
struct i2c_timing {
  bool ok = false;
  bool fast = false; // SPEED 2 (fast, fast plus) or 1 (standard)
  std::uint16_t hcnt = 0, lcnt = 0;
  std::uint8_t spklen = 0;
  std::uint16_t sda_hold = 0;
  std::uint32_t hz = 0; // the rate the counts give, at or below the request
};
// Not ok for a zero clock or rate, a rate past fast-mode plus (1 MHz), or counts past their
// fields at this clock.
constexpr i2c_timing i2c_timing_for(std::uint32_t clk_hz, std::uint32_t baud) noexcept {
  i2c_timing timing;
  if (clk_hz == 0 || baud == 0 || baud > 1'000'000)
    return timing;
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
    return timing;
  // IC_SDA_TX_HOLD may not pass LCNT - 2 (Table 1137): 300 ns is under the low period
  // less two cycles at every rate up to 1 MHz (the tests check it across clocks).
  const std::uint64_t hold = cycles_ns(300);
  timing.ok = true;
  timing.fast = fast;
  timing.hcnt = static_cast<std::uint16_t>(hcnt);
  timing.lcnt = static_cast<std::uint16_t>(lcnt);
  timing.spklen = static_cast<std::uint8_t>(spk);
  timing.sda_hold = static_cast<std::uint16_t>(hold);
  timing.hz = static_cast<std::uint32_t>(clk_hz / (low + high));
  return timing;
}

// Why the block aborted a transfer, from IC_TX_ABRT_SOURCE. Several causes may be set; the
// first in this order wins: the address refused, a data byte refused, arbitration lost,
// the driver's ABORT. Any other source (or none) is `other`: a fault.
enum class abort_cause : std::uint8_t { address_nack, data_nack, arbitration_lost, user, other };
// An abort's cause and how many commands it flushed (decode_abort's result).
struct abort_info {
  abort_cause cause = abort_cause::other;
  std::uint32_t flushed = 0; // TX_FLUSH_CNT: commands discarded from the TX FIFO
};
constexpr abort_info decode_abort(std::uint32_t source) noexcept {
  using namespace i2c_regs;
  abort_info a;
  a.flushed = source >> abrt_flush_shift;
  if ((source & abrt_7b_addr_noack) != 0)
    a.cause = abort_cause::address_nack;
  else if ((source & abrt_txdata_noack) != 0)
    a.cause = abort_cause::data_nack;
  else if ((source & abrt_arb_lost) != 0)
    a.cause = abort_cause::arbitration_lost;
  else if ((source & abrt_user_abrt) != 0)
    a.cause = abort_cause::user;
  return a;
}

// The FIFO depths IC_COMP_PARAM_1 reports (12.2.17: RX_BUFFER_DEPTH 15:8 and
// TX_BUFFER_DEPTH 23:16, each the depth less one). Zero for a register that reads all ones
// (a dropped link) or a depth below 2.
struct i2c_fifo_depths {
  std::uint32_t tx = 0, rx = 0;
};
constexpr i2c_fifo_depths decode_comp_param_1(std::uint32_t param) noexcept {
  if (param == 0xffff'ffffu)
    return {};
  const std::uint32_t rx = ((param >> 8) & 0xffu) + 1, tx = ((param >> 16) & 0xffu) + 1;
  if (rx < 2 || tx < 2)
    return {};
  return {tx, rx};
}

// The bus lines for recovery, open drain: `to_gpio` takes both from the I2C block, released
// (the pull-ups hold them high); `to_i2c` gives them back; `pull_*(true)` pulls a line low,
// `pull_*(false)` releases it; `scl()` and `sda()` read the lines.
template <class L>
concept i2c_lines = requires(L& l, bool on) {
  { l.to_gpio() } noexcept;
  { l.to_i2c() } noexcept;
  { l.pull_scl(on) } noexcept;
  { l.pull_sda(on) } noexcept;
  { l.scl() } noexcept -> std::same_as<bool>;
  { l.sda() } noexcept -> std::same_as<bool>;
};

// No recovery lines: a stuck bus cannot be seen or freed (see i2c.hpp's "Without lines").
struct no_lines {
  void to_gpio() noexcept {}
  void to_i2c() noexcept {}
  void pull_scl(bool) noexcept {}
  void pull_sda(bool) noexcept {}
  [[nodiscard]] bool scl() noexcept { return true; }
  [[nodiscard]] bool sda() noexcept { return true; }
};
static_assert(i2c_lines<no_lines>);

} // namespace vtr::designware
