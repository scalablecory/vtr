// A register model of DW_apb_i2c as a master (i2c_bus.hpp's registers, the RP2350 datasheet
// 12.2), with the bus in virtual time and i2c::sim::target models on it. Used by
// designware_i2c_test directly and, behind RP1's endpoint model, by rp1_i2c_test. Not for
// images.
//
// Modelled (12.2's description): IC_ENABLE with ABORT and IC_ENABLE_STATUS; IC_CON, IC_TAR
// and the SCL counts writable only while disabled (a write while enabled is counted in
// `config_live` and ignored); the TX FIFO of IC_DATA_CMD commands and the RX FIFO, each
// `depth` deep (IC_COMP_PARAM_1 says so); IC_TXFLR, IC_RXFLR, IC_STATUS; IC_RAW_INTR_STAT
// with RX_FULL (above IC_RX_TL) and TX_EMPTY (at or below IC_TX_TL) as levels and TX_ABRT,
// STOP_DET, START_DET, RX_OVER, TX_OVER latched until their clear (or IC_CLR_INTR) is read;
// IC_INTR_STAT and IC_INTR_MASK; the interrupt output (`on_irq`). A command is taken from
// the TX FIFO when its byte begins: a START (or RESTART, when its RESTART bit is set or the
// direction changes) and the address, then nine clocks a byte at the rate the counts give
// (high HCNT + SPKLEN + 7, low LCNT + 1 cycles, 12.2.14.1) plus any stretch. A read waits for
// RX FIFO room (RX_FIFO_FULL_HLD_CTRL) and is not acknowledged when its command has STOP or
// the next command is a write or a RESTART. With the TX FIFO empty mid-transaction the master
// holds the bus. STOP on a command with STOP.
// Aborts (12.2.10.4): the address or a written byte refused, arbitration lost, or the
// driver's ABORT set TX_ABRT with IC_TX_ABRT_SOURCE's cause and TX_FLUSH_CNT, flush the TX
// FIFO and hold it flushed until IC_CLR_TX_ABRT (or IC_CLR_INTR) is read; all but arbitration
// send STOP. ABORT lets the byte in progress (and its stretch) finish first. Disabling stops
// a transfer after its byte with a STOP and flushes both FIFOs.
// Read into the IP where 12.2 is silent (README, "To verify on hardware"): SDA held low at a
// START is arbitration lost on the address; TX_FLUSH_CNT counts the commands left in the
// TX FIFO and those written while it is held flushed; a target's stretch follows the acknowledge of the byte before (or of the
// address).
// Misuse counted: `config_live`, `lost_cmds` (a command while disabled), `tx_over` (written
// full), `rx_under` (read empty), `unknown` (an offset without a register).
// Faults: `fail_next` (the next transaction aborts with ABRT_SBYTE_ACKDET: fault),
// `stall_next` (the next transaction takes nothing and ignores ABORT until disabled),
// `lose_at` (arbitration lost at that data byte of the next transaction, 0 the address,
// -1 none), `stretch_at`/`stretch` (a target holds SCL that long before that data byte),
// `sda_hold_pulses` (a target holds SDA low until that many SCL pulses, -1 for good),
// `scl_stuck` (SCL held low: nothing moves).
#pragma once

#include <array>
#include <cstdint>
#include <vtr/designware/i2c_bus.hpp>
#include <vtr/i2c/sim.hpp>
#include <vtr/time/time.hpp>

namespace vtr::designware::testing {

// The models' virtual time.
struct vclock {
  time::instant t{};
  [[nodiscard]] time::instant now() const noexcept { return t; }
};

class i2c_model {
public:
  struct options {
    std::uint32_t clock_hz = 200'000'000; // ic_clk
    std::uint32_t depth = 32;             // both FIFOs (RP1 3.5.1)
    std::uint32_t comp_type = i2c_regs::comp_type_value;
  };
  i2c_model() : i2c_model(options{}) {}
  explicit i2c_model(const options& o) : o_(o) {}
  i2c_model(const i2c_model&) = delete;
  i2c_model& operator=(const i2c_model&) = delete;

  // --- the test's side ------------------------------------------------------------------
  bool connect(std::uint8_t address, i2c::sim::target& t) noexcept {
    for (auto& e : targets_)
      if (e.t == nullptr) {
        e = {address, &t};
        return true;
      }
    return false;
  }
  // The next bus event, or max while the bus waits on the driver.
  [[nodiscard]] time::instant next_due() const noexcept {
    if (!busy_)
      return time::instant::max();
    return !stretch_seen_ && stretch_from_ < due_ ? stretch_from_ : due_;
  }
  void advance_to(time::instant t) noexcept {
    while (busy_ && next_due() <= t) {
      clock.t = next_due();
      if (!stretch_seen_ && stretch_from_ < due_) {
        stretch_seen_ = true;
        lines_changed();
        continue;
      }
      finish_byte();
      kick();
    }
    if (t > clock.t)
      clock.t = t;
  }
  // SCL and SDA as the bus has them (a recovery's lines read these).
  [[nodiscard]] bool scl_low() const noexcept {
    return scl_stuck || (busy_ && stretch_from_ < due_ && clock.t >= stretch_from_);
  }
  [[nodiscard]] bool sda_low() const noexcept { return sda_hold_pulses != 0; }
  // A rising edge of SCL driven from outside the block (a recovery's pulse).
  void scl_pulse() noexcept {
    ++scl_pulses;
    if (sda_hold_pulses > 0 && --sda_hold_pulses == 0)
      lines_changed();
  }
  // A STOP driven from outside (a recovery's).
  void external_stop() noexcept { ++external_stops; }
  void set_scl_stuck(bool on) noexcept {
    scl_stuck = on;
    lines_changed();
    if (!on)
      kick();
  }
  void set_sda_hold(int pulses) noexcept {
    sda_hold_pulses = pulses;
    lines_changed();
  }

  vclock clock;
  void (*on_irq)(void* ctx, bool level) = nullptr;
  void (*on_lines)(void* ctx) = nullptr; // scl_low() or sda_low() changed
  void* hook_ctx = nullptr;

  bool fail_next = false, stall_next = false, scl_stuck = false;
  bool gone = false; // the link dropped: reads all ones, writes lost
  int lose_at = -1, stretch_at = -1, sda_hold_pulses = 0;
  time::duration stretch{};

  unsigned config_live = 0, lost_cmds = 0, tx_over = 0, rx_under = 0, unknown = 0;
  std::uint64_t starts = 0, stops = 0, aborts = 0, scl_pulses = 0, external_stops = 0;
  std::uint64_t config_writes = 0; // writes of the disabled-only registers
  std::uint32_t max_rx_level = 0, max_tx_level = 0;
  std::uint32_t con = 0x7f, tar = 0x55, ss_hcnt = 0x28, ss_lcnt = 0x2f, fs_hcnt = 0x06,
                fs_lcnt = 0x0d, spklen = 7, sda_hold = 1, intr_mask = 0x8ff, rx_tl = 0, tx_tl = 0;
  [[nodiscard]] bool enabled() const noexcept { return en_status_; }
  [[nodiscard]] bool irq() const noexcept { return irq_; }
  // The SCL rate the counts give.
  [[nodiscard]] std::uint32_t hz() const noexcept {
    const bool fast = ((con >> 1) & 3u) >= 2;
    const std::uint32_t cycles =
        (fast ? fs_hcnt : ss_hcnt) + spklen + 7 + (fast ? fs_lcnt : ss_lcnt) + 1;
    return o_.clock_hz / (cycles == 0 ? 1 : cycles);
  }
  [[nodiscard]] unsigned violations() const noexcept {
    return config_live + lost_cmds + tx_over + rx_under + unknown + widths;
  }

  // --- the block's side (32-bit accesses from the block's base) ---------------------------
  std::uint32_t read(std::uint32_t off) noexcept;
  void write(std::uint32_t off, std::uint32_t v) noexcept;

  // The model as a regs::bus; an access of another width is counted in `widths`.
  class bus {
  public:
    explicit bus(i2c_model& m) noexcept : m_(&m) {}
    template <class T>
    T read(std::uint32_t off) noexcept {
      if constexpr (sizeof(T) != 4)
        ++m_->widths;
      return static_cast<T>(m_->read(off));
    }
    template <class T>
    void write(std::uint32_t off, T v) noexcept {
      if constexpr (sizeof(T) != 4)
        ++m_->widths;
      m_->write(off, static_cast<std::uint32_t>(v));
    }

  private:
    i2c_model* m_;
  };
  unsigned widths = 0;

private:
  struct entry {
    std::uint8_t a = 0;
    i2c::sim::target* t = nullptr;
  };
  template <std::size_t N>
  struct fifo {
    std::array<std::uint32_t, N> v{};
    std::uint32_t head = 0, count = 0;
    void push(std::uint32_t x) noexcept {
      v[(head + count) % N] = x;
      ++count;
    }
    std::uint32_t pop() noexcept {
      const std::uint32_t x = v[head];
      head = (head + 1) % N;
      --count;
      return x;
    }
    [[nodiscard]] std::uint32_t at(std::uint32_t i) const noexcept { return v[(head + i) % N]; }
    void clear() noexcept { head = count = 0; }
  };
  static constexpr std::size_t max_depth = 256;

  i2c::sim::target* find(std::uint32_t a) noexcept {
    for (auto& e : targets_)
      if (e.t != nullptr && e.a == a)
        return e.t;
    return nullptr;
  }
  [[nodiscard]] std::uint32_t raw() const noexcept {
    using namespace i2c_regs;
    std::uint32_t r = latched_;
    if (rx_.count > rx_tl)
      r |= intr_rx_full;
    if (tx_.count <= tx_tl)
      r |= intr_tx_empty;
    if (active_ || busy_)
      r |= 1u << 8; // ACTIVITY
    return r;
  }
  void update_irq() noexcept {
    const bool now = (raw() & intr_mask) != 0;
    if (now != irq_) {
      irq_ = now;
      if (on_irq != nullptr)
        on_irq(hook_ctx, now);
    }
  }
  void lines_changed() noexcept {
    if (on_lines != nullptr)
      on_lines(hook_ctx);
  }
  void send_stop() noexcept {
    if (active_ && target_ != nullptr && target_started_)
      target_->stop();
    if (active_) {
      ++stops;
      latched_ |= i2c_regs::intr_stop_det;
    }
    active_ = false;
    target_started_ = false;
  }
  void abort(std::uint32_t cause, bool stop) noexcept;
  void kick() noexcept;
  void finish_byte() noexcept;
  void disable_now() noexcept;

  options o_;
  std::array<entry, 8> targets_{};
  fifo<max_depth> tx_, rx_;
  std::uint32_t latched_ = 0, abrt_source_ = 0;
  bool en_ = false, en_status_ = false, abort_req_ = false, disable_req_ = false;
  bool held_ = false;    // TX FIFO flushed until IC_CLR_TX_ABRT
  bool stalled_ = false; // stall_next took effect
  bool irq_ = false;
  // The transaction on the bus and the byte in progress.
  bool active_ = false, read_dir_ = false, target_started_ = false, busy_ = false;
  bool byte_start_ = false; // the byte in progress begins with a (RE)START and the address
  bool stretch_seen_ = true;
  i2c::sim::target* target_ = nullptr;
  std::uint32_t cmd_ = 0, data_index_ = 0;
  bool first_ = true; // the next START begins a new transaction (faults apply)
  int lose_now_ = -1, stretch_now_ = -1;
  time::instant due_{}, stretch_from_{};
};

// --- register access ------------------------------------------------------------------------

inline std::uint32_t i2c_model::read(std::uint32_t off) noexcept {
  using namespace i2c_regs;
  if (gone)
    return 0xffff'ffffu;
  std::uint32_t v = 0;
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
    v = rx_.pop();
    kick();
    update_irq();
    return v;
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
    v = (raw() & 0x7fffu) != 0 ? 1u : 0u;
    latched_ = 0;
    held_ = false;
    abrt_source_ = 0;
    kick();
    update_irq();
    return v;
  case clr_tx_abrt:
    v = (latched_ & intr_tx_abrt) != 0 ? 1u : 0u;
    latched_ &= ~intr_tx_abrt;
    held_ = false;
    abrt_source_ = 0;
    kick();
    update_irq();
    return v;
  case clr_stop_det:
    v = (latched_ & intr_stop_det) != 0 ? 1u : 0u;
    latched_ &= ~intr_stop_det;
    update_irq();
    return v;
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
    return (o_.depth - 1) << 16 | (o_.depth - 1) << 8 | 0x2u << 2 | 0x2u;
  case comp_version:
    return 0x3230'322au; // "202*"
  case comp_type:
    return o_.comp_type;
  default:
    ++unknown;
    return 0;
  }
}

inline void i2c_model::write(std::uint32_t off, std::uint32_t v) noexcept {
  using namespace i2c_regs;
  // Registers writable only while the block is disabled.
  if (gone)
    return;
  auto config = [&](std::uint32_t& r, std::uint32_t mask) {
    ++config_writes;
    if (en_status_)
      ++config_live;
    else
      r = v & mask;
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
    intr_mask = v & 0x1fffu;
    break;
  case i2c_regs::rx_tl:
    rx_tl = v & 0xffu;
    break;
  case i2c_regs::tx_tl:
    tx_tl = v & 0xffu;
    break;
  case data_cmd:
    if (!en_status_) {
      ++lost_cmds;
    } else if (held_) {
      // Flushed: the abort holds the FIFO empty until IC_CLR_TX_ABRT, and counts the command.
      const std::uint32_t n = (abrt_source_ >> abrt_flush_shift) + 1;
      abrt_source_ = (abrt_source_ & ((1u << abrt_flush_shift) - 1)) |
                     (n > 0x1ffu ? 0x1ffu : n) << abrt_flush_shift;
    } else if (tx_.count >= o_.depth) {
      ++tx_over;
      latched_ |= 1u << 3;
    } else {
      tx_.push(v & 0x7ffu);
      if (tx_.count > max_tx_level)
        max_tx_level = tx_.count;
    }
    kick();
    break;
  case enable:
    if ((v & enable_abort) != 0 && en_status_ && !stalled_)
      abort_req_ = true;
    en_ = (v & enable_enable) != 0;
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
  i2c::sim::target* t = find(tar & 0x7fu);
  std::int64_t extra = t != nullptr ? t->stretch_ns() : 0;
  // A stretch before data byte k follows the acknowledge of byte k - 1 (of the address for
  // byte 0).
  if (stretch_now_ >= 0 &&
      data_index_ == static_cast<std::uint32_t>(stretch_now_ == 0 ? 0 : stretch_now_ - 1)) {
    extra += stretch.ns;
    stretch_now_ = -1;
  }
  due_ = clock.t + time::nanoseconds(ns + extra);
  stretch_from_ = extra > 0 ? clock.t + time::nanoseconds(ns) : time::instant::max();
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
    const bool last = (cmd_ & cmd_stop) != 0 ||
                      (tx_.count != 0 && ((tx_.at(0) & cmd_read) == 0 ||
                                          (tx_.at(0) & cmd_restart) != 0));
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
