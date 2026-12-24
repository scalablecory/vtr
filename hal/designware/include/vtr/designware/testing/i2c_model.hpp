// A register model of DW_apb_i2c as a master (i2c_bus.hpp's registers, the RP2350 datasheet
// 12.2), with the bus in virtual time and i2c::sim::target models on it. Used by
// designware_i2c_test directly and, behind RP1's endpoint model, by rp1_i2c_test. Not for
// images. The bodies are in detail/i2c_model.hpp.
//
// Modelled (12.2's description): IC_ENABLE with ABORT and IC_ENABLE_STATUS; IC_CON, IC_TAR and the
// SCL counts writable only while disabled (a write while enabled is counted in `config_live` and
// ignored); the TX FIFO of IC_DATA_CMD commands and the RX FIFO, each `depth` deep (IC_COMP_PARAM_1
// says so, or reads 0); IC_TXFLR, IC_RXFLR, IC_STATUS; IC_RAW_INTR_STAT with RX_FULL (above
// IC_RX_TL) and TX_EMPTY (at or below IC_TX_TL) as levels and TX_ABRT, STOP_DET, START_DET,
// RX_OVER, TX_OVER latched until their clear (or IC_CLR_INTR) is read; IC_INTR_STAT and
// IC_INTR_MASK; the interrupt output (`on_irq`). A command is taken from the TX FIFO when its byte
// begins: a START (or RESTART, when its RESTART bit is set or the direction changes) and the
// address, then nine clocks a byte at the rate the counts give (high HCNT + SPKLEN + 7, low LCNT +
// 1 cycles, 12.2.14.1) plus any stretch. A read waits for RX FIFO room (RX_FIFO_FULL_HLD_CTRL) and
// is not acknowledged when its command has STOP or the next command is a write or a RESTART. With
// the TX FIFO empty mid-transaction the master holds the bus. STOP on a command with STOP. Aborts
// (12.2.10.4): the address or a written byte refused, arbitration lost, or the driver's ABORT set
// TX_ABRT with IC_TX_ABRT_SOURCE's cause and TX_FLUSH_CNT, flush the TX FIFO and hold it flushed
// until IC_CLR_TX_ABRT (or IC_CLR_INTR) is read; all but arbitration send STOP. ABORT lets the byte
// in progress (and its stretch) finish first. Disabling stops a transfer after its byte with a STOP
// and flushes both FIFOs. Read into the IP where 12.2 is silent (README, "To verify on hardware"):
// SDA held low at a START is arbitration lost on the address; TX_FLUSH_CNT counts the commands left
// in the TX FIFO and those written while it is held flushed; a target's stretch follows the
// acknowledge of the byte before (or of the address). Misuse counted: `config_live`, `lost_cmds` (a
// command while disabled), `tx_over` (written full), `rx_under` (read empty), `unknown` (an offset
// without a register), `widths`. Faults: `fail_next` (the next transaction aborts with
// ABRT_SBYTE_ACKDET: fault), `stall_next` (the next transaction takes nothing and ignores ABORT
// until disabled), `lose_at` (arbitration lost at that data byte of the next transaction, 0 the
// address, -1 none), `stretch_at`/`stretch` (a target holds SCL that long before that data byte),
// `sda_hold_pulses` (a target holds SDA low until that many SCL pulses, -1 for good), `scl_stuck`
// (SCL held low: nothing moves), `gone`.
#pragma once

#include <array>
#include <cstdint>
#include <vtr/designware/i2c_bus.hpp>
#include <vtr/designware/testing/vclock.hpp>
#include <vtr/i2c/sim.hpp>
#include <vtr/time/time.hpp>

namespace vtr::designware::testing {

// One DW_apb_i2c block and its bus (see the header comment).
class i2c_model {
public:
  // The block's build parameters.
  struct options {
    std::uint32_t clock_hz = 200'000'000; // ic_clk
    std::uint32_t depth = 32;             // both FIFOs (RP1 3.5.1)
    std::uint32_t comp_type = i2c_regs::comp_type_value;
    bool tells_depth = true; // false: IC_COMP_PARAM_1 reads 0, as the RP2350's does
  };
  i2c_model() : i2c_model(options{}) {}
  explicit i2c_model(const options& opts) : o_(opts) {}
  i2c_model(const i2c_model&) = delete;
  i2c_model& operator=(const i2c_model&) = delete;

  // --- the test's side ------------------------------------------------------------------
  // Puts `device` (which must outlive the model) at 7-bit `address`; false when 8 are on.
  bool connect(std::uint8_t address, i2c::sim::target& device) noexcept {
    for (auto& e : targets_)
      if (e.device == nullptr) {
        e = {address, &device};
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
  // Runs the bus up to `until` and sets the clock there.
  void advance_to(time::instant until) noexcept {
    while (busy_ && next_due() <= until) {
      clock.at = next_due();
      if (!stretch_seen_ && stretch_from_ < due_) {
        stretch_seen_ = true;
        lines_changed();
        continue;
      }
      finish_byte();
      kick();
    }
    if (until > clock.at)
      clock.at = until;
  }
  // SCL and SDA as the bus has them (a recovery's lines read these).
  [[nodiscard]] bool scl_low() const noexcept {
    return scl_stuck || (busy_ && stretch_from_ < due_ && clock.at >= stretch_from_);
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
  void write(std::uint32_t off, std::uint32_t value) noexcept;

  // The model as a regs::bus; an access of another width is counted in `widths`.
  class bus {
  public:
    explicit bus(i2c_model& model) noexcept : m_(&model) {}
    template <class T>
    T read(std::uint32_t off) noexcept {
      if constexpr (sizeof(T) != 4)
        ++m_->widths;
      return static_cast<T>(m_->read(off));
    }
    template <class T>
    void write(std::uint32_t off, T value) noexcept {
      if constexpr (sizeof(T) != 4)
        ++m_->widths;
      m_->write(off, static_cast<std::uint32_t>(value));
    }

  private:
    i2c_model* m_;
  };
  unsigned widths = 0;

  // SCL and SDA as pins that the driver moves by hand (designware::i2c_lines), open drain: a
  // pull released is a pulse, or a STOP. The model outlives them.
  struct lines {
    i2c_model* model = nullptr;
    bool taken = false; // from the block: between to_gpio() and to_i2c()
    bool scl_pulled = false, sda_pulled = false;
    unsigned takes = 0;
    void to_gpio() noexcept {
      taken = true;
      ++takes;
    }
    void to_i2c() noexcept { taken = false; }
    void pull_scl(bool on) noexcept {
      if (scl_pulled && !on)
        model->scl_pulse();
      scl_pulled = on;
    }
    void pull_sda(bool on) noexcept {
      if (sda_pulled && !on && !scl_pulled)
        model->external_stop();
      sda_pulled = on;
    }
    [[nodiscard]] bool scl() noexcept { return !scl_pulled && !model->scl_low(); }
    [[nodiscard]] bool sda() noexcept { return !sda_pulled && !model->sda_low(); }
  };

private:
  struct entry {
    std::uint8_t address = 0;
    i2c::sim::target* device = nullptr;
  };
  template <std::size_t N>
  struct fifo {
    std::array<std::uint32_t, N> slots{};
    std::uint32_t head = 0, count = 0;
    void push(std::uint32_t x) noexcept {
      slots[(head + count) % N] = x;
      ++count;
    }
    std::uint32_t pop() noexcept {
      const std::uint32_t x = slots[head];
      head = (head + 1) % N;
      --count;
      return x;
    }
    [[nodiscard]] std::uint32_t at(std::uint32_t i) const noexcept { return slots[(head + i) % N]; }
    void clear() noexcept { head = count = 0; }
  };
  static constexpr std::size_t max_depth = 256;

  i2c::sim::target* find(std::uint32_t address) noexcept {
    for (auto& e : targets_)
      if (e.device != nullptr && e.address == address)
        return e.device;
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

} // namespace vtr::designware::testing

#include <vtr/designware/detail/i2c_model.hpp>
