// Synopsys DW_apb_i2s as decision 0088's I²S controller (vtr/i2s/i2s.hpp) over the block's
// registers: one stereo stream port on channel 0, the I²S format, 16-, 24- and 32-bit samples,
// in the clock-controller role (the block built as a master) or the target role (built as a
// slave), its FIFOs serviced by interrupt or by poll; no DMA. Any `regs::bus` reaches the
// block: RP1's I2S0 to I2S2 through a BAR window (vtr/rp1/i2s.hpp), or a memory-mapped
// instance directly.
//
// Registers (i2s_regs): every offset and field is `unverified:` read from the behaviour of
// Linux's sound/soc/dwc driver (its local.h names the registers) and RP1 Peripherals 3.7,
// which says RP1's instances are DW_apb_i2s 1.11a with 16-entry FIFOs of 32-bit words; no
// register list was available (README, "To verify on hardware"). Assumed with them: the
// TX FIFO takes LTHR then RTHR as one stereo entry and the RX FIFO gives LRBR then RRBR;
// ISR is the channel's raw status and IMR (a set bit masks) gates only the interrupt line;
// TXFE is the TX FIFO at or below TFCR and RXDA the RX FIFO above RFCR; TFCR and RFCR may be
// rewritten while the channel runs; a word holds its sample in its low WLEN bits.
//
// The clocks. In the controller role the block divides nothing: its bit clock is its i2s_sclk
// input (`clock_hz`), so the frame rate is clock_hz / (2 x CCR's WSS); open() refuses a rate
// more than rate_tolerance_ppm from that (unsupported). In the target role the far end clocks
// the block and the frame rate is the configured one, used only for the bounds.
//
// The stream (completions come from poll()):
//   Writes. The first write after open() or stop() starts the stream: TXFFR, TFCR, TER, IER,
//   as much of the queue as the FIFO holds, ITER, then CER (controller role). Frames go into
//   LTHR/RTHR while the FIFO has room. The driver never reads the FIFO's level: when ISR's
//   TXFE is set with TFCR at t, at most t frames are left in it, so every frame pushed before
//   the last t has left for the wire. A write completes when its last frame has (TFCR lowered
//   to the frames queued after it). When the queue runs dry the transmitter stays on and the
//   block sends silence; a write that starts a frame or more after the FIFO was seen empty has
//   `discontinuity` set and is counted in i2s_stats::underruns.
//   Reads. The first read starts capture: RXFFR, RFCR, RER, IER, IRER, CER. RXDA with RFCR at r
//   says r + 1 frames wait; they are read (LRBR, RRBR) into the read's spare room. RFCR follows
//   the read's remaining frames, so the last ones need not wait for a full chunk. Capture runs
//   on with no read queued and the FIFO fills: a read that starts a frame or more after the
//   last ended, or finds RXFO set, flushes the RX FIFO first (the frames that arrived unread
//   are dropped), has `discontinuity` set and is counted in i2s_stats::overruns. RXFO while a
//   read fills (it was serviced too late) is the same: flushed, counted, and that read has
//   `discontinuity` (its gap lies within it).
//   Cancel: a queued operation completes canceled; a write partly in the FIFO stops there and
//   completes canceled with what went when that has played; a filling read completes canceled
//   with the frames it has. stop(): the clocks and both directions stop and are flushed at
//   once; poll() completes everything with stopped and what moved.
//
// Failures: ISR reading all ones (a dropped link) is fault for both directions and counted in
// `gone`; TXFO (a write to a full FIFO, which the driver never makes) is fault for writes.
// A direction that makes no progress within its bound (the FIFO's frames and the next chunk's,
// plus `slack`: in the target role, no clock came) is timeout. Each disables and flushes its
// direction; the next operation starts it afresh, with `discontinuity` set.
//
// Interrupts (`interrupts`): IMR unmasks TXFE and TXFO while writes are in the FIFO, RXDA and
// RXFO while a read fills; the block's line wakes poll(). Without them poll() runs at
// next_due(): every half chunk, or every frame while a write's last frames drain (so a gap
// under one frame may go unreported in polled mode).
//
// Not offered: the left-justified, right-justified and DSP formats (unsupported), channels 1
// to 3 (TDM through more data lines), WLEN 12 and 20, SCLKG clock gating, DMA.
//
// Context: one core; poll(), open() and stop() are not interrupt-safe.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/i2s/i2s.hpp>
#include <vtr/io/op_queue.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/time/time.hpp>

namespace vtr::designware {

// unverified: Linux sound/soc/dwc/local.h and RP1 Peripherals 3.7 (see the header comment).
namespace i2s_regs {
inline constexpr std::uint32_t ier = 0x00, irer = 0x04, iter = 0x08, cer = 0x0c, ccr = 0x10,
                               rxffr = 0x14, txffr = 0x18;
// Channel n's registers are at channel_base + channel_stride * n plus these.
inline constexpr std::uint32_t channel_base = 0x20, channel_stride = 0x40;
inline constexpr std::uint32_t lrbr = 0x00, lthr = 0x00, rrbr = 0x04, rthr = 0x04, rer = 0x08,
                               ter = 0x0c, rcr = 0x10, tcr = 0x14, isr = 0x18, imr = 0x1c,
                               ror = 0x20, tor = 0x24, rfcr = 0x28, tfcr = 0x2c, rff = 0x30,
                               tff = 0x34;
// Channel 0's, which the driver uses.
inline constexpr std::uint32_t ch0 = channel_base;
inline constexpr std::uint32_t comp_param_2 = 0x1f0, comp_param_1 = 0x1f4, comp_version = 0x1f8,
                               comp_type = 0x1fc;
// CCR: WSS 4:3 (0: 16 bit clocks a word, 1: 24, 2: 32), SCLKG 2:0 (0: no gating).
inline constexpr std::uint32_t ccr_wss_shift = 3;
// TCR and RCR: WLEN 2:0.
inline constexpr std::uint32_t wlen_16 = 2, wlen_24 = 4, wlen_32 = 5;
// ISR and IMR.
inline constexpr std::uint32_t int_rxda = 1u << 0, int_rxfo = 1u << 1, int_txfe = 1u << 4,
                               int_txfo = 1u << 5,
                               int_all = int_rxda | int_rxfo | int_txfe | int_txfo;
// TFCR and RFCR: the trigger level, 3:0.
inline constexpr std::uint32_t fcr_mask = 0xf;
// COMP_PARAM_1: APB_DATA_WIDTH 1:0 (0: 8, 1: 16, 2: 32 bits), FIFO_DEPTH_GLOBAL 3:2 (depth
// 2 << n), MODE_EN 4 (master), TX_ENABLED 5, RX_ENABLED 6, TX_WORDSIZE_0 18:16.
// COMP_PARAM_2: RX_WORDSIZE_0 2:0. A word size code is 0: 12 bits, 1: 16, 2: 20, 3: 24, 4: 32.
inline constexpr std::uint32_t comp1_apb_shift = 0, comp1_depth_shift = 2, comp1_master = 1u << 4,
                               comp1_tx = 1u << 5, comp1_rx = 1u << 6, comp1_tx_size_shift = 16,
                               comp2_rx_size_shift = 0;
} // namespace i2s_regs

// The bits a COMP_PARAM word size code stands for, 0 for a code past 32 bits.
constexpr std::uint32_t i2s_word_size_bits(std::uint32_t code) noexcept {
  constexpr std::array<std::uint32_t, 8> bits{12, 16, 20, 24, 32, 0, 0, 0};
  return bits[code & 7u];
}

// A controller's configuration; copied in.
struct i2s_config {
  std::uint32_t clock_hz = 0; // i2s_sclk, the bit clock in the controller role; 0: unknown
  std::uint32_t rate_tolerance_ppm = 5'000;      // the frame rate's allowed error (controller)
  time::duration slack = time::milliseconds(10); // added to each direction's bound
  bool interrupts = false;                       // IMR set: the block's interrupt wakes poll()
  // Refuses a negative slack.
  [[nodiscard]] constexpr bool valid() const noexcept { return slack >= time::duration::zero(); }
};

// What the controller counted since it was built.
struct i2s_stats {
  std::uint64_t underruns = 0; // writes after the FIFO ran dry (discontinuity)
  std::uint64_t overruns = 0;  // reads after frames were dropped, and RXFO while one filled
  std::uint64_t timeouts = 0;  // directions that made no progress within their bound
  std::uint64_t faults = 0;    // TXFO
  std::uint64_t gone = 0;      // ISR or COMP_PARAM reads of all ones
};

// What start() found in COMP_PARAM_1 and COMP_PARAM_2.
struct i2s_build {
  std::uint32_t fifo_depth = 0; // stereo entries in each FIFO
  bool master = false;          // MODE_EN: drives the clocks (controller role) or takes them
  bool tx = false, rx = false;  // TX_ENABLED, RX_ENABLED
  std::uint32_t tx_bits = 0, rx_bits = 0; // channel 0's widest word in each direction
};

namespace detail {
// A request's parameters: a read's frames (0 for a write).
struct i2s_params {
  std::uint32_t frames = 0;
};
// A queued operation's state, set by submit and by the driver as it moves.
struct i2s_payload {
  std::uint32_t frames = 0;      // the read's frames, or the write's
  std::uint32_t done = 0;        // frames moved so far
  std::uint32_t epoch = 0;       // the controller's epoch at submit: older ones were stopped
  bool cancel = false;           // Ops::cancel
  bool discontinuity = false;    // reported in its completion
  std::uint32_t transferred = 0; // bytes, set at its completion
};
} // namespace detail

// A DW_apb_i2s block as an i2s::controller (see the header comment).
template <regs::bus B, time::clock Clock, std::size_t Depth = 8>
class i2s_controller {
  static_assert(Depth >= 2);
  using queue_type = io::op_queue<detail::i2s_payload, Depth>;
  using slot = typename queue_type::slot;

public:
  static constexpr std::size_t queue_depth = Depth;

  // io::slot_awaiter's policies, one queue for each direction. For the awaiter only.
  template <bool Read>
  struct stream_ops {
    using backend_type = i2s_controller;
    using table_type = typename queue_type::table_type;
    using params_type = detail::i2s_params;
    using result_type = i2s::completion;
    static table_type& table(i2s_controller& ctl) noexcept {
      return Read ? ctl.rx_q_.table() : ctl.tx_q_.table();
    }
    static io::result<bool> submit(i2s_controller& ctl, slot& op,
                                   const params_type& params) noexcept {
      return ctl.submit(Read, op, params);
    }
    static void cancel(i2s_controller&, slot& op) noexcept { op.payload.cancel = true; }
    static result_type finish(i2s_controller&, slot& op) noexcept;
    static result_type fail(io::error why, vtr::lease&& buffer) noexcept;
  };
  using write_ops = stream_ops<false>;
  using read_ops = stream_ops<true>;

  // The open stream (i2s::port). Destroying it stops the stream and closes the port.
  class port {
  public:
    port() noexcept = default;
    port(port&& other) noexcept : c_(std::exchange(other.c_, nullptr)) {}
    port& operator=(port&& other) noexcept {
      if (this != &other) {
        reset();
        c_ = std::exchange(other.c_, nullptr);
      }
      return *this;
    }
    port(const port&) = delete;
    port& operator=(const port&) = delete;
    ~port() { reset(); }

    io::slot_awaiter<write_ops> write(vtr::lease buffer, io::cancel_token cancel = {}) noexcept {
      return {*c_, std::move(buffer), detail::i2s_params{0}, cancel};
    }
    io::slot_awaiter<read_ops> read(vtr::lease buffer, std::uint32_t frames,
                                    io::cancel_token cancel = {}) noexcept {
      return {*c_, std::move(buffer), detail::i2s_params{frames}, cancel};
    }
    [[nodiscard]] const i2s::stream_config& config() const noexcept { return c_->stream_; }
    [[nodiscard]] std::uint32_t frame_rate() const noexcept { return c_->rate_; }
    void stop() noexcept { c_->stop_stream(); }

  private:
    friend class i2s_controller;
    explicit port(i2s_controller* c) noexcept : c_(c) {}
    void reset() noexcept {
      if (c_ != nullptr) {
        c_->stop_stream();
        c_->open_ = false;
      }
      c_ = nullptr;
    }
    i2s_controller* c_ = nullptr;
  };
  using port_type = port;

  // `clock` outlives the controller. Nothing is written until start().
  i2s_controller(B bus, Clock& clock, const i2s_config& cfg) noexcept
      : bus_(bus), clock_(&clock), cfg_(cfg) {}
  i2s_controller(const i2s_controller&) = delete;
  i2s_controller& operator=(const i2s_controller&) = delete;

  // Reads COMP_PARAM_1 and COMP_PARAM_2 (i2s_build), disables the block and both directions,
  // masks channel 0's interrupts and flushes its FIFOs. invalid_argument for a config valid()
  // refuses; fault when a COMP_PARAM reads all ones, the block has neither direction, or a
  // direction's word size is below 16 bits or the APB is narrower than 32. open() refuses
  // (fault) until it succeeds. in_use, with nothing touched, while the port is open.
  [[nodiscard]] i2s::result<void> start() noexcept;
  [[nodiscard]] bool started() const noexcept { return build_.fifo_depth != 0; }
  [[nodiscard]] const i2s_build& build() const noexcept { return build_; }
  // Replaces i2s_config::clock_hz (for an attachment whose clock is set after it was built):
  // in_use while the port is open, as the open stream's rate rests on it.
  i2s::result<void> set_clock_hz(std::uint32_t hz) noexcept {
    if (open_)
      return std::unexpected(i2s::error::in_use);
    cfg_.clock_hz = hz;
    return {};
  }

  // Opens the port: invalid_argument for what i2s::check_config refuses; fault before
  // start(); unsupported for another format, a sample of other than 16, 24 or 32 bits or one
  // wider than the block's words, a slot of other than 16, 24 or 32 bits, the role the block
  // was not built for, and in the controller role no clock_hz or a rate it misses by more
  // than rate_tolerance_ppm; in_use when open. Writes CCR, TCR and RCR.
  [[nodiscard]] i2s::result<port> open(const i2s::stream_config& cfg) noexcept;

  // --- io::event_source -----------------------------------------------------------------
  // Completes stopped and canceled operations, services both FIFOs and starts what waits.
  // True if it completed an operation.
  bool poll() noexcept;
  // When poll() must run again at the latest (instant::max() when nothing waits).
  [[nodiscard]] time::instant next_due() const noexcept;

  // --- observation ------------------------------------------------------------------------
  [[nodiscard]] std::size_t in_flight() const noexcept {
    return tx_q_.in_flight() + rx_q_.in_flight();
  }
  [[nodiscard]] const i2s_stats& stats() const noexcept { return stats_; }
  // The duration of `frames` frames at the stream's rate (rounded up to a nanosecond).
  [[nodiscard]] time::duration frames_time(std::uint64_t frames) const noexcept;

private:
  // A write that has frames in the FIFO: its frames are numbered in the stream from `start`;
  // `pushed` of `frames` are in; `cut` when a cancel stopped it there.
  struct tx_entry {
    io::op_id id{};
    std::uint64_t start = 0;
    std::uint32_t frames = 0, pushed = 0;
    bool cut = false;
  };

  std::uint32_t rd(std::uint32_t off) noexcept { return bus_.template read<std::uint32_t>(off); }
  void wr(std::uint32_t off, std::uint32_t v) noexcept {
    bus_.template write<std::uint32_t>(off, v);
  }
  [[nodiscard]] std::uint32_t chunk() const noexcept { return build_.fifo_depth / 2; }

  io::result<bool> submit(bool read, slot& s, const detail::i2s_params& p) noexcept;
  bool finish_stopped() noexcept;
  bool step_tx(time::instant now, std::uint32_t isr) noexcept;
  bool step_rx(time::instant now, std::uint32_t isr) noexcept;
  void start_tx(time::instant now) noexcept;
  void start_rx() noexcept;
  void push(std::uint32_t room, time::instant now) noexcept;
  bool begin_write(time::instant now) noexcept;
  bool begin_read(time::instant now) noexcept;
  void read_frames(std::uint32_t n) noexcept;
  void set_tfcr() noexcept;
  void set_rfcr() noexcept;
  void update_mask() noexcept;
  bool complete_tx_front(i2s::error e) noexcept;
  bool complete_rx(i2s::error e) noexcept;
  bool fail_tx(i2s::error e) noexcept;
  bool fail_rx(i2s::error e) noexcept;
  void stop_tx_hw() noexcept;
  void stop_rx_hw() noexcept;
  void stop_clock_if_idle() noexcept;
  void stop_stream() noexcept;
  [[nodiscard]] std::uint32_t entry_left(const tx_entry& e) const noexcept;
  [[nodiscard]] slot* tx_slot(const tx_entry& e) noexcept { return tx_q_.table().lookup(e.id); }

  B bus_;
  Clock* clock_;
  i2s_config cfg_;
  i2s_build build_{}; // from start(); fifo_depth 0: not started
  bool open_ = false;
  i2s::stream_config stream_{};
  std::uint32_t rate_ = 0, wlen_bits_ = 16;
  // A frame lasts frame_num_ / frame_den_ ns.
  std::uint64_t frame_num_ = 1, frame_den_ = 1;
  bool clock_on_ = false; // CER (controller role) and IER written 1
  // stop() counts epochs: an operation submitted before the last stop() completes stopped.
  // stop_pending_ is set by stop() until poll() has completed them.
  std::uint32_t epoch_ = 0;
  bool stop_pending_ = false;

  // Writes: those not yet in the FIFO, those in it (a ring, oldest first), the stream's
  // frames pushed and those known to have left, TFCR as written, and the state.
  queue_type tx_q_;
  std::array<tx_entry, Depth> ring_{};
  std::size_t ring_head_ = 0, ring_count_ = 0;
  std::uint64_t pushed_ = 0, left_ = 0;
  std::uint32_t tfcr_ = 0;
  bool tx_on_ = false;     // the transmitter runs (ITER)
  bool tx_fresh_ = false;  // the stream started and no write has begun yet
  bool tx_gap_ = false;    // the next write follows a failure: discontinuity
  time::instant dry_at_{}; // when the FIFO was seen empty with nothing queued
  time::instant tx_deadline_{}, tx_poll_{};

  // Reads: those queued, the one filling, RFCR as written, and the state.
  queue_type rx_q_;
  slot* active_ = nullptr;
  io::op_id active_id_{};
  std::uint32_t rfcr_ = 0;
  bool rx_on_ = false;      // the receiver runs (IRER)
  bool rx_gap_ = false;     // the next read follows a failure: discontinuity
  time::instant idle_at_{}; // when the last read ended
  time::instant rx_deadline_{}, rx_poll_{};

  std::uint32_t imr_ = ~0u; // IMR as written
  i2s_stats stats_{};
};

} // namespace vtr::designware

#include <vtr/designware/detail/i2s.hpp>
