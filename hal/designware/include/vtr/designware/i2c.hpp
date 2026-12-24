// Synopsys DW_apb_i2c as a master: the no-OS implementation of decision 0088's I²C
// controller (vtr/i2c/i2c.hpp) over the block's registers (i2c_bus.hpp, from the RP2350
// datasheet 12.2). Any `regs::bus` reaches the block: RP1's I2C0 to I2C6 through a BAR
// window (vtr/rp1/i2c.hpp), or a memory-mapped instance directly. 7-bit addresses,
// standard, fast and fast-plus rates.
//
// A transaction (poll() moves it; completions come from poll()):
//   1. Program: IC_ENABLE 0, then IC_ENABLE_STATUS's IC_EN read until clear (bounded by
//      `enable_bound`; IC_CON, IC_TAR and the SCL counts are writable only while disabled,
//      12.2.10.3); IC_CON (master, the speed, RESTART_EN, TX_EMPTY_CTRL,
//      RX_FIFO_FULL_HLD_CTRL), the counts for the device's rate (i2c_timing_for), IC_TAR,
//      IC_ENABLE 1.
//   2. Run: one IC_DATA_CMD per data byte, in buffer order: RESTART on the first byte of every
//      segment after the first, READ on a read segment's, STOP on the last. Commands go in
//      while the TX FIFO has room and no more reads are outstanding than the RX FIFO holds;
//      IC_RXFLR's bytes are taken. A probe (one empty write segment) is one READ with STOP
//      whose byte is dropped: the block cannot send an address alone.
//   3. Done: STOP_DET with every command issued and every read taken.
// Failures (each completes the transaction, `transferred` counting the data bytes moved):
//   TX_ABRT    IC_TX_ABRT_SOURCE decides (decode_abort): the address refused is nack_address,
//              a written byte refused nack_data, arbitration lost arbitration_lost (the
//              lines are then checked, see below), anything else fault. TX_FLUSH_CNT says how
//              many commands never started, so the command that failed is the last one
//              taken: `transferred` is the commands taken less that one. IC_CLR_TX_ABRT is
//              read to release the flushed FIFO.
//   No progress  neither the TX FIFO nor the RX FIFO moved for `stretch_bound` plus a byte's
//              time, or the transaction passed its bound (twice its bus time plus
//              `stretch_bound` and `slack`): with SCL low (a target stretching) it is
//              clock_stretch_timeout, otherwise timeout. IC_ENABLE's ABORT is set and waited
//              for (bounded by `stretch_bound`); the bytes taken before it are counted. An
//              ABORT that never finishes (SCL held low for good) leaves the block disabled
//              by force; the next transaction finds it so.
//   Disable    IC_EN not clearing within `enable_bound` (the block still on a bus held
//              low): the lines are recovered and the disable tried once more; still on is
//              bus_stuck with nothing sent (timeout without lines).
//   all ones   a status register reading 0xffffffff (a dropped link) is fault.
// Stuck bus (with lines): after an arbitration loss or a disable that never finishes, the
// lines are taken from the block (bus_recovery below): idle lines leave the result as it
// was; a target holding SDA is clocked free (up to nine pulses, then a STOP) and, if nothing
// of the transaction had moved, the transaction runs again once; a line still low is
// bus_stuck. SDA held low before a START is seen by the block as arbitration lost on the
// address (the model's reading of the IP; README, "To verify on hardware").
// Without lines (`no_lines`): an arbitration loss is reported as such, a stall is timeout
// (SCL cannot be read), and a stuck bus is never freed.
//
// Interrupts (`interrupts`): IC_INTR_MASK enables TX_ABRT and STOP_DET always, TX_EMPTY while
// commands wait for TX FIFO room (IC_TX_TL half the FIFO), RX_FULL while reads are
// outstanding (IC_RX_TL one below the reads expected, at most half the FIFO); the block's
// line wakes poll(). Without them the caller polls (by next_due() or a timer).
//
// Not offered: 10-bit addresses (unsupported in attach: RP1's instances address 7 bits as a
// master, 3.5.1), high speed, the general call, SMBus quick commands, target mode, DMA;
// stopping a transaction mid-way on cancel (it finishes).
//
// Context: one core; poll() and attach() are not interrupt-safe (the platform's handler only
// raises a line).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/designware/i2c_bus.hpp>
#include <vtr/i2c/i2c.hpp>
#include <vtr/io/op_queue.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/time/time.hpp>

namespace vtr::designware {

// A controller's configuration; copied in.
struct i2c_config {
  std::uint32_t clock_hz = 0;     // required: ic_clk (RP1: clk_sys)
  std::uint32_t max_hz = 400'000; // the bus's highest rate (its pull-ups), up to 1 MHz
  time::duration stretch_bound = time::milliseconds(25); // SMBus's tTIMEOUT
  time::duration enable_bound = time::milliseconds(1);   // IC_EN following IC_ENABLE
  time::duration slack = time::milliseconds(2);          // added to each transaction's bound
  bool interrupts = false; // IC_INTR_MASK set: the block's interrupt wakes poll()
  // The entries of each FIFO, for a block whose IC_COMP_PARAM_1 is not implemented and reads
  // 0 (RP2040 and RP2350: 16). A block that tells its depths is believed instead.
  std::uint32_t fifo_depth = 0;
  // Refuses no clock, a rate of 0 or past fast-mode plus, a bound that is not positive, and a
  // FIFO of one entry or more than 256 (0: the block has to tell).
  [[nodiscard]] constexpr bool valid() const noexcept {
    return clock_hz != 0 && max_hz != 0 && max_hz <= 1'000'000 &&
           stretch_bound > time::duration::zero() && enable_bound > time::duration::zero() &&
           slack >= time::duration::zero() && fifo_depth != 1 && fifo_depth <= 256;
  }
};

// What the controller counted since it was built.
struct i2c_stats {
  std::uint64_t timeouts = 0;         // transactions ended as timeout
  std::uint64_t stretch_timeouts = 0; // ended as clock_stretch_timeout
  std::uint64_t forced_disables = 0;  // ABORTs that never finished
  std::uint64_t recoveries = 0;       // times the lines were found low and clocked
  std::uint64_t stuck = 0;            // recoveries that left a line low
  std::uint64_t retries = 0;          // transactions run again after a freed bus
  std::uint64_t gone = 0;             // status reads of all ones
};

// Clocks a target holding SDA free, as a stepper (RP2350 12.2.13.1; the I2C specification
// 3.1.16): the lines taken from the block; nothing more if both are high; otherwise SCL
// waited for (a target may stretch: up to 20 half periods), then up to nine SCL pulses
// until SDA is released, then a STOP (SDA low, then released while SCL is high), and the
// lines given back. step() runs what is due and says when to call again.
template <i2c_lines Lines>
class bus_recovery {
public:
  // What step() found: still running, both lines already high, SDA freed, SDA still held.
  enum class outcome : std::uint8_t { running, idle, freed, stuck };
  // `half`: half an SCL period at the bus's rate (at least 5 us).
  void begin(time::instant now, time::duration half) noexcept {
    pc_ = state::take;
    due_ = now;
    half_ = half;
    pulses_ = waits_ = 0;
  }
  outcome step(Lines& lines, time::instant now) noexcept;
  [[nodiscard]] time::instant due() const noexcept { return due_; }
  [[nodiscard]] unsigned pulses() const noexcept { return pulses_; }

private:
  enum class state : std::uint8_t {
    take,
    wait_scl,
    pulse,
    stop_scl,
    stop_sda,
    stop_rise,
    stop_end
  };
  outcome finish(Lines& lines, outcome o) noexcept;
  state pc_ = state::take;
  time::instant due_{};
  time::duration half_{};
  unsigned pulses_ = 0, waits_ = 0;
};

namespace detail {
// One transfer's request: the device, its rate's counts and the message.
struct i2c_params {
  i2c::device_config config{};
  i2c_timing timing{};
  i2c::message msg{};
};
// A queued transfer's state: set by submit, `transferred` by the running transfer.
struct i2c_payload {
  i2c_params params{};
  bool cancel = false;
  std::uint32_t transferred = 0;
};
} // namespace detail

// A DW_apb_i2c block as an i2c::controller (see the header comment).
template <regs::bus B, time::clock Clock, i2c_lines Lines = no_lines, std::size_t Depth = 8,
          std::size_t Devices = 8>
class i2c_controller {
  using queue_type = io::op_queue<detail::i2c_payload, Depth>;
  using slot = typename queue_type::slot;

public:
  static constexpr std::size_t queue_depth = Depth;
  static constexpr bool has_lines = !std::is_same_v<Lines, no_lines>;

  // io::slot_awaiter's policy. For the awaiter only.
  struct transfer_ops {
    using backend_type = i2c_controller;
    using table_type = typename queue_type::table_type;
    using params_type = detail::i2c_params;
    using result_type = i2c::completion;
    static table_type& table(i2c_controller& ctl) noexcept { return ctl.q_.table(); }
    static io::result<bool> submit(i2c_controller& ctl, slot& op,
                                   const params_type& params) noexcept {
      return ctl.submit(op, params);
    }
    static void cancel(i2c_controller&, slot& op) noexcept { op.payload.cancel = true; }
    static result_type finish(i2c_controller&, slot& op) noexcept {
      i2c::result<void> st{};
      if (0 > op.result)
        st = std::unexpected(static_cast<i2c::error>(-op.result));
      return {st, op.payload.transferred, std::move(op.buffer)};
    }
    static result_type fail(io::error why, vtr::lease&& buffer) noexcept {
      return {std::unexpected(why == io::error::no_buffer_space ? i2c::error::no_buffer_space
                              : why == io::error::canceled      ? i2c::error::canceled
                              : why == io::error::io_failure    ? i2c::error::fault
                                                                : i2c::error::invalid_argument),
              0, std::move(buffer)};
    }
  };

  // One 7-bit address on this controller (i2c::device).
  class device {
  public:
    device() noexcept = default;
    device(device&& other) noexcept
        : c_(std::exchange(other.c_, nullptr)), cfg_(other.cfg_), t_(other.t_) {}
    device& operator=(device&& other) noexcept {
      if (this != &other) {
        reset();
        c_ = std::exchange(other.c_, nullptr);
        cfg_ = other.cfg_;
        t_ = other.t_;
      }
      return *this;
    }
    device(const device&) = delete;
    device& operator=(const device&) = delete;
    ~device() { reset(); }

    io::slot_awaiter<transfer_ops> transfer(vtr::lease buffer, const i2c::message& msg,
                                            io::cancel_token cancel = {}) noexcept {
      return {*c_, std::move(buffer), detail::i2c_params{cfg_, t_, msg}, cancel};
    }
    [[nodiscard]] const i2c::device_config& config() const noexcept { return cfg_; }
    [[nodiscard]] std::uint32_t clock_hz() const noexcept { return c_ == nullptr ? 0 : t_.hz; }

  private:
    friend class i2c_controller;
    device(i2c_controller* c, const i2c::device_config& cfg, const i2c_timing& t) noexcept
        : c_(c), cfg_(cfg), t_(t) {}
    void reset() noexcept {
      if (c_ != nullptr)
        c_->unbind(cfg_.address);
      c_ = nullptr;
    }
    i2c_controller* c_ = nullptr;
    i2c::device_config cfg_{};
    i2c_timing t_{};
  };
  using device_type = device;

  // `clock` outlives the controller. Nothing is written until start().
  i2c_controller(B bus, Clock& clock, const i2c_config& cfg, Lines lines = Lines{}) noexcept
      : bus_(bus), clock_(&clock), cfg_(cfg), lines_(std::move(lines)) {}
  i2c_controller(const i2c_controller&) = delete;
  i2c_controller& operator=(const i2c_controller&) = delete;

  // Checks the block, masks its interrupts and disables it (the first transaction waits for IC_EN
  // to clear): invalid_argument for a config valid() refuses; fault when IC_COMP_TYPE is not
  // DW_apb_i2c's (all ones: the link is down), or IC_COMP_PARAM_1 gives no FIFO depths and, where
  // it reads 0, `fifo_depth` gives none either. attach() and transfers refuse (fault) until it
  // succeeds. It may be called again: in_use, with nothing touched, while a transfer is queued or
  // running; otherwise bound devices stay bound, and work again once it succeeds.
  [[nodiscard]] i2c::result<void> start() noexcept;
  [[nodiscard]] bool started() const noexcept { return tx_depth_ != 0; }
  // The FIFO depths in use since start(): the block's, or the config's.
  [[nodiscard]] i2c_fifo_depths fifo_depths() const noexcept { return {tx_depth_, rx_depth_}; }

  // Binds an address: invalid_argument for a malformed one; unsupported for a 10-bit one or
  // a rate no SCL counts reach from this clock; fault before start(); in_use when bound;
  // no_buffer_space with every binding taken. The bus runs at the lower of the device's and
  // the config's rate (clock_hz() says what the counts give).
  [[nodiscard]] i2c::result<device> attach(const i2c::device_config& cfg) noexcept;

  // --- io::event_source -----------------------------------------------------------------
  // Completes canceled queued transactions, moves the active one on and starts the next.
  // True if it completed one.
  bool poll() noexcept;
  // When poll() must run again at the latest (instant::max() when nothing waits): a bound,
  // a recovery step, or now when a transaction is queued.
  [[nodiscard]] time::instant next_due() const noexcept;

  // --- observation ------------------------------------------------------------------------
  [[nodiscard]] std::size_t in_flight() const noexcept { return q_.in_flight(); }
  [[nodiscard]] const i2c_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] Lines& lines() noexcept { return lines_; }

private:
  enum class phase : std::uint8_t { idle, disabling, running, aborting, recovering };
  struct binding {
    std::uint8_t address = 0;
    bool used = false;
  };
  void unbind(i2c::address a) noexcept {
    for (auto& b : bound_)
      if (b.used && b.address == a.value)
        b.used = false;
  }
  std::uint32_t rd(std::uint32_t off) noexcept { return bus_.template read<std::uint32_t>(off); }
  void wr(std::uint32_t off, std::uint32_t v) noexcept {
    bus_.template write<std::uint32_t>(off, v);
  }

  io::result<bool> submit(slot& s, const detail::i2c_params& p) noexcept;
  bool start_next() noexcept;
  void begin(time::instant now) noexcept;
  bool step() noexcept;
  bool step_disabling(time::instant now) noexcept;
  bool step_running(time::instant now) noexcept;
  bool step_aborting(time::instant now) noexcept;
  bool step_recovering(time::instant now) noexcept;
  void program() noexcept;
  std::uint32_t command(std::uint32_t i) const noexcept;
  std::uint32_t read_index(std::uint32_t k) const noexcept;
  void feed(std::uint32_t txflr) noexcept;
  void drain(std::uint32_t rxflr) noexcept;
  void update_mask() noexcept;
  bool begin_abort(i2c::error e, time::instant now) noexcept;
  bool on_abort(std::uint32_t source, time::instant now) noexcept;
  bool begin_recovery(i2c::error e, time::instant now) noexcept;
  void force_disable() noexcept;
  bool complete(std::uint32_t transferred, i2c::error e) noexcept;
  [[nodiscard]] std::uint32_t commands() const noexcept;
  [[nodiscard]] time::duration byte_time() const noexcept;

  B bus_;
  Clock* clock_;
  i2c_config cfg_;
  Lines lines_;
  queue_type q_;
  std::array<binding, Devices> bound_{};
  std::uint32_t tx_depth_ = 0, rx_depth_ = 0; // from start(); 0: not started
  i2c_timing programmed_{};                   // the counts the block holds (not ok: unknown)
  // The active transaction: its slot, id and phase; the commands issued, the commands the
  // block has taken from the TX FIFO (from a recovery on: the bytes it had moved), the
  // reads issued, read (into the buffer) and expected; the RX_TL and mask last written;
  // whether it is a probe, already ran again after a recovery, or already retried a
  // disable.
  slot* active_ = nullptr;
  io::op_id active_id_{};
  phase phase_ = phase::idle;
  std::uint32_t issued_ = 0, taken_ = 0, reads_issued_ = 0, got_ = 0, reads_total_ = 0;
  std::uint32_t rx_tl_ = ~0u, mask_ = ~0u;
  bool probe_ = false, retried_ = false, disable_retried_ = false;
  i2c::error pending_{}; // the result an abort or recovery in progress ends with
  // The transaction's bound, its last progress, the next poll without interrupts, and the
  // bound of a disable or abort in progress.
  time::instant deadline_{}, progress_at_{}, poll_due_{}, phase_due_{};
  bus_recovery<Lines> recovery_{};
  i2c_stats stats_{};
};

} // namespace vtr::designware

#include <vtr/designware/detail/i2c.hpp>
