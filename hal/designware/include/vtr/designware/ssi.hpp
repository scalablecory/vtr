// Synopsys DW_apb_ssi as an SPI master (Motorola frame format): the no-OS implementation of
// decision 0088's SPI controller (vtr/spi/spi.hpp) over the block's registers. Any
// `regs::bus` reaches the block: RP1's SPI0 to SPI3, SPI5, SPI6 and SPI8 through a BAR window
// (vtr/rp1/spi.hpp), or a memory-mapped instance directly.
//
// Registers: the RP2040 datasheet 4.10 documents DW_apb_ssi v4.01a in full (4.10.13, the
// list and each register's fields), which is where every offset and field below comes from;
// RP1 Peripherals 3.6 says RP1's instances are v4.02a. Read from Linux's spi-dw behaviour,
// not a document (`unverified:` at each, README "To verify on hardware"): the FIFO depth found
// by writing TXFTLR and RXFTLR until a value does not stick, DFS in CTRLR0 3:0 or DFS_32 in
// 20:16 found by which one takes a write, and that a master with SER clear holds the words
// written until SER selects a line.
//
// Chip selects. The block drives its own SS_n lines (native, `native_selects` of them,
// active low) only while its TX FIFO holds words: if the FIFO runs dry mid-transaction the
// line is released. A native chip select therefore carries only transactions that fit the
// FIFO (more is unsupported, refused before the bus moves): the words go in with SER clear,
// then SER selects the line and the block clocks them out in one burst. Longer transactions,
// active-high selects and chip-select setup and hold times need a GPIO chip select (`Cs`, an
// ssi_chip_selects): the driver asserts it, waits cs_setup_ns, feeds the FIFO as it drains
// (the clock stops while it is empty, the select stays), waits cs_hold_ns after the block is
// idle and releases it. Chip selects are numbered native first (0 to native_selects - 1),
// then the GPIO ones. With GPIO selects SER selects SS_n 0, whose pin the composition must
// not route to a device.
//
// A transaction (poll() moves it; completions come from poll()):
//   1. A device's next transaction starts no sooner than cs_idle_ns after its last released
//      its select. SSIENR 0 (flushing both FIFOs; CTRLR0 and BAUDR are writable only while
//      disabled); CTRLR0 (the word size, SCPH and SCPOL for the mode, TMOD transmit and
//      receive), BAUDR (the smallest even divider at or below the device's rate), TXFTLR,
//      SER, SSIENR 1.
//   2. Words go into DR while TXFLR leaves room and no more are in flight than the RX FIFO
//      holds (so it cannot overflow); RXFLR's words are taken. A write segment's received
//      words are dropped, a read segment's stored (the fill word out), an exchange's stored
//      over what went out.
//   3. Every word back and SR's BUSY clear: the select released (after cs_hold_ns for a
//      GPIO one), SSIENR 0.
// Failures: RXOI (a received word lost) is fault; a register reading all ones (a dropped
// link) is fault; a transaction past its bound (twice its bus time plus the select times and
// `slack`) is timeout. Each releases the select and disables the block.
//
// Interrupts (`interrupts`): IMR enables RXOI always while a transaction runs and RXFI while
// words are in flight (RXFTLR one below them, at most half the FIFO); each word sent brings
// one back, so RXFI also says when the TX FIFO has room. The block's line wakes poll().
// Without them the caller polls (next_due() says when).
//
// DMA (`Dma`, an ssi_dma: ssi_axi_dma in ssi_dma.hpp; no_ssi_dma, the default, costs
// nothing). Every transaction is offered to the DMA path first: in step 1, after TXFTLR,
// the path's two chains start (ssi_dma.hpp), then DMATDLR (the TX FIFO's depth less the
// burst), DMARDLR (the burst less one) and DMACR (TDMAE, RDMAE); SER stays clear and
// SSIENR 1 lets the engine fill the TX FIFO. Once it holds the first words (as many as the
// transaction has, up to the depth less the burst) and, for a GPIO select, cs_setup_ns has
// passed, SER selects the line. The transaction ends when both chains are done (every word
// back) and SR's BUSY is clear; the chains are stopped before the block is disabled on any
// failure, and DMACR cleared. RXOI, a chain's error (fault), the bound (timeout) and a
// dropped link end it as above; `transferred` is what the RX chain moved. With the engine
// keeping the TX FIFO from running dry, a native select carries a transaction of any
// length (the FIFO-burst limit applies only without DMA, or when the path refuses the
// lease: then the words go through the FIFO, and a native select past it is unsupported;
// a wedged channel makes that fault). A DMA path whose channel would not stop leaves the
// transaction's lease with the controller: the completion is fault with no buffer.
//
// Not offered: LSB first, half duplex (no 3-wire mode in this frame format), words below 4
// bits, dual and quad I/O, TI SSP and Microwire, target mode (RP1's SPI4 and SPI7), the
// RX sample delay; stopping a transaction mid-way on cancel (it finishes).
//
// Context: one core; poll() and attach() are not interrupt-safe.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/op_queue.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/spi/spi.hpp>
#include <vtr/time/time.hpp>

namespace vtr::designware {

namespace ssi_regs { // RP2040 datasheet 4.10.13
inline constexpr std::uint32_t ctrlr0 = 0x00, ctrlr1 = 0x04, ssienr = 0x08, ser = 0x10,
                               baudr = 0x14, txftlr = 0x18, rxftlr = 0x1c, txflr = 0x20,
                               rxflr = 0x24, sr = 0x28, imr = 0x2c, isr = 0x30, risr = 0x34,
                               txoicr = 0x38, rxoicr = 0x3c, rxuicr = 0x40, icr = 0x48,
                               dmacr = 0x4c, dmatdlr = 0x50, dmardlr = 0x54, idr = 0x58,
                               ssi_version_id = 0x5c, dr0 = 0x60;
// DMACR: RDMAE 0, TDMAE 1.
inline constexpr std::uint32_t dmacr_rdmae = 1u << 0, dmacr_tdmae = 1u << 1;
// CTRLR0: DFS 3:0 (frame size - 1, when the block takes it there), FRF 5:4 (0 Motorola),
// SCPH 6, SCPOL 7, TMOD 9:8 (0 transmit and receive), DFS_32 20:16, SSTE 24 (with
// SCPH 0, SS_n goes inactive between words; the driver keeps it 0).
inline constexpr std::uint32_t ctrlr0_scph = 1u << 6, ctrlr0_scpol = 1u << 7, dfs_mask = 0xfu,
                               dfs32_shift = 16, dfs32_mask = 0x1fu << 16, ctrlr0_sste = 1u << 24;
// SR: BUSY, TFNF, TFE, RFNE, RFF.
inline constexpr std::uint32_t sr_busy = 1u << 0, sr_tfnf = 1u << 1, sr_tfe = 1u << 2,
                               sr_rfne = 1u << 3, sr_rff = 1u << 4;
// IMR, ISR and RISR: TXEI, TXOI, RXUI, RXOI, RXFI.
inline constexpr std::uint32_t int_txe = 1u << 0, int_txo = 1u << 1, int_rxu = 1u << 2,
                               int_rxo = 1u << 3, int_rxf = 1u << 4;
inline constexpr std::uint32_t max_baudr = 0xfffe; // SCKDV 15:0, even
} // namespace ssi_regs

// The divider for a device whose highest rate is max_hz: the smallest even SCKDV with
// clock_hz / SCKDV <= max_hz, or 0 when even the largest is too fast.
constexpr std::uint32_t ssi_divider(std::uint32_t clock_hz, std::uint32_t max_hz) noexcept {
  if (max_hz == 0 || clock_hz == 0)
    return 0;
  std::uint64_t d = (std::uint64_t{clock_hz} + max_hz - 1) / max_hz;
  if (d < 2)
    d = 2;
  d += d & 1u;
  return d > ssi_regs::max_baudr ? 0 : static_cast<std::uint32_t>(d);
}

// GPIO chip selects: `count()` of them, `drive(i, level)` sets line i to `level` (the driver
// computes the level from the device's polarity).
template <class C>
concept ssi_chip_selects = requires(C& c, const C& cc, std::uint32_t i, bool level) {
  { cc.count() } noexcept -> std::same_as<std::uint32_t>;
  { c.drive(i, level) } noexcept;
};
// No GPIO chip selects: the native ones only.
struct no_gpio_selects {
  [[nodiscard]] std::uint32_t count() const noexcept { return 0; }
  void drive(std::uint32_t, bool) noexcept {}
};
static_assert(ssi_chip_selects<no_gpio_selects>);

// What a DMA path's begin() did: started, refused for this lease (the controller moves it by
// the FIFO instead, where it can) or broken (a wedged channel: nothing can be started).
enum class ssi_dma_start : std::uint8_t { started, refused, broken };
// Where a DMA path's transfer is.
enum class ssi_dma_state : std::uint8_t { running, done, failed };

// No DMA path: ssi_controller moves every word through the FIFO.
struct no_ssi_dma {
  static constexpr bool enabled = false;
  ssi_dma_start begin(vtr::lease&, const spi::message&, std::uint8_t, std::uint32_t,
                      std::uint32_t) noexcept {
    return ssi_dma_start::refused;
  }
  ssi_dma_state poll() noexcept { return ssi_dma_state::failed; }
  bool finish() noexcept { return true; }
  [[nodiscard]] std::uint32_t received() const noexcept { return 0; }
};

// A DMA path for ssi_controller (ssi_axi_dma in ssi_dma.hpp): `enabled`; begin(lease,
// message, word bits, fill word, burst); poll(); finish() (stops what runs, unmaps; false
// when a channel is wedged and the lease must not be reused); received() (bytes into the RX
// chain).
template <class D>
concept ssi_dma = requires(D& d, const D& cd, vtr::lease& buffer, const spi::message& msg,
                           std::uint8_t bits, std::uint32_t word) {
  { D::enabled } -> std::convertible_to<bool>;
  { d.begin(buffer, msg, bits, word, word) } noexcept -> std::same_as<ssi_dma_start>;
  { d.poll() } noexcept -> std::same_as<ssi_dma_state>;
  { d.finish() } noexcept -> std::same_as<bool>;
  { cd.received() } noexcept -> std::same_as<std::uint32_t>;
};
static_assert(ssi_dma<no_ssi_dma>);

// A controller's configuration; copied in.
struct ssi_config {
  std::uint32_t clock_hz = 0;       // required: ssi_clk (RP1: clk_sys)
  std::uint32_t native_selects = 0; // the instance's SS_n lines, up to 16 (RP1 3.6.1's table)
  time::duration slack = time::milliseconds(2); // added to each transaction's bound
  bool interrupts = false;                      // IMR set: the block's interrupt wakes poll()
  // Refuses no clock, more than 16 native selects, and a negative slack.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return clock_hz != 0 && native_selects <= 16 && slack >= time::duration::zero();
  }
};

// What the controller counted since it was built.
struct ssi_stats {
  std::uint64_t timeouts = 0;    // transactions ended as timeout
  std::uint64_t overruns = 0;    // ended as fault by RXOI
  std::uint64_t gone = 0;        // register reads of all ones
  std::uint64_t dma = 0;         // transactions the DMA path moved
  std::uint64_t dma_refused = 0; // transactions the DMA path refused (moved by the FIFO)
  std::uint64_t dma_faults = 0;  // ended as fault by a chain's error
  std::uint64_t quarantined = 0; // leases kept because a channel would not stop
};

namespace detail {
// One transfer's request: the device, its divider and the message.
struct ssi_params {
  spi::device_config config{};
  std::uint32_t baudr = 0;
  spi::message msg{};
};
// A queued transfer's state: set by submit, `transferred` by the running transfer.
struct ssi_payload {
  ssi_params params{};
  bool cancel = false;
  std::uint32_t transferred = 0;
};
} // namespace detail

inline constexpr std::uint32_t ssi_max_selects = 32; // native and GPIO together

// A DW_apb_ssi block as an spi::controller (see the header comment).
template <regs::bus B, time::clock Clock, ssi_chip_selects Cs = no_gpio_selects,
          std::size_t Depth = 8, ssi_dma Dma = no_ssi_dma>
class ssi_controller {
  using queue_type = io::op_queue<detail::ssi_payload, Depth>;
  using slot = typename queue_type::slot;

public:
  static constexpr std::size_t queue_depth = Depth;

  // io::slot_awaiter's policy. For the awaiter only.
  struct transfer_ops {
    using backend_type = ssi_controller;
    using table_type = typename queue_type::table_type;
    using params_type = detail::ssi_params;
    using result_type = spi::completion;
    static table_type& table(ssi_controller& ctl) noexcept { return ctl.q_.table(); }
    static io::result<bool> submit(ssi_controller& ctl, slot& op,
                                   const params_type& params) noexcept {
      return ctl.submit(op, params);
    }
    static void cancel(ssi_controller&, slot& op) noexcept { op.payload.cancel = true; }
    static result_type finish(ssi_controller&, slot& op) noexcept {
      spi::result<void> st{};
      if (0 > op.result)
        st = std::unexpected(static_cast<spi::error>(-op.result));
      if (op.retained) // a DMA channel would not stop: the lease stays with the slot
        return {st, op.payload.transferred, {}};
      return {st, op.payload.transferred, std::move(op.buffer)};
    }
    static result_type fail(io::error why, vtr::lease&& buffer) noexcept {
      return {std::unexpected(why == io::error::no_buffer_space ? spi::error::no_buffer_space
                              : why == io::error::canceled      ? spi::error::canceled
                              : why == io::error::unsupported   ? spi::error::unsupported
                              : why == io::error::io_failure    ? spi::error::fault
                                                                : spi::error::invalid_argument),
              0, std::move(buffer)};
    }
  };

  // One chip select on this controller (spi::device).
  class device {
  public:
    device() noexcept = default;
    device(device&& other) noexcept
        : c_(std::exchange(other.c_, nullptr)), cfg_(other.cfg_), baudr_(other.baudr_) {}
    device& operator=(device&& other) noexcept {
      if (this != &other) {
        reset();
        c_ = std::exchange(other.c_, nullptr);
        cfg_ = other.cfg_;
        baudr_ = other.baudr_;
      }
      return *this;
    }
    device(const device&) = delete;
    device& operator=(const device&) = delete;
    ~device() { reset(); }

    io::slot_awaiter<transfer_ops> transfer(vtr::lease buffer, const spi::message& msg,
                                            io::cancel_token cancel = {}) noexcept {
      return {*c_, std::move(buffer), detail::ssi_params{cfg_, baudr_, msg}, cancel};
    }
    [[nodiscard]] const spi::device_config& config() const noexcept { return cfg_; }
    [[nodiscard]] std::uint32_t clock_hz() const noexcept {
      return c_ == nullptr ? 0 : c_->cfg_.clock_hz / baudr_;
    }

  private:
    friend class ssi_controller;
    device(ssi_controller* c, const spi::device_config& cfg, std::uint32_t baudr) noexcept
        : c_(c), cfg_(cfg), baudr_(baudr) {}
    void reset() noexcept {
      if (c_ != nullptr)
        c_->unbind(cfg_.chip_select);
      c_ = nullptr;
    }
    ssi_controller* c_ = nullptr;
    spi::device_config cfg_{};
    std::uint32_t baudr_ = 0;
  };
  using device_type = device;

  // `clock` outlives the controller. Nothing is written until start().
  ssi_controller(B bus, Clock& clock, const ssi_config& cfg, Cs selects = Cs{},
                 Dma dma = Dma{}) noexcept
      : bus_(bus), clock_(&clock), cfg_(cfg), cs_(std::move(selects)), dma_(std::move(dma)) {}
  ssi_controller(const ssi_controller&) = delete;
  ssi_controller& operator=(const ssi_controller&) = delete;

  // Disables the block, masks its interrupts and finds its FIFO depths and word-size field
  // (see the header comment): invalid_argument for a config valid() refuses; fault when a
  // register reads all ones or neither word-size field takes a write, or a FIFO is below 2.
  // attach() and transfers refuse (fault) until it succeeds. It may be called again: in_use,
  // with nothing touched, while a transfer is queued or running; otherwise bound devices stay
  // bound, and work again once it succeeds.
  [[nodiscard]] spi::result<void> start() noexcept;
  [[nodiscard]] bool started() const noexcept { return tx_depth_ != 0; }
  [[nodiscard]] std::uint32_t tx_depth() const noexcept { return tx_depth_; }
  [[nodiscard]] std::uint32_t rx_depth() const noexcept { return rx_depth_; }
  // 16, or 32 with DFS_32.
  [[nodiscard]] std::uint32_t max_word_bits() const noexcept { return max_bits_; }

  // Binds a chip select: invalid_argument for a malformed configuration or a chip select
  // past the native and GPIO ones; unsupported for what the block cannot do (LSB first, half
  // duplex, a word size outside 4 to max_word_bits(), a rate below clock_hz / 65534, and on a
  // native select active high or setup or hold above half a clock); fault before start();
  // in_use when bound. A GPIO select is driven to its idle level at once.
  [[nodiscard]] spi::result<device> attach(const spi::device_config& cfg) noexcept;

  // --- io::event_source -----------------------------------------------------------------
  // Completes canceled queued transactions, moves the active one on and starts the next.
  // True if it completed one.
  bool poll() noexcept;
  // When poll() must run again at the latest (instant::max() when nothing waits).
  [[nodiscard]] time::instant next_due() const noexcept;

  // --- observation ------------------------------------------------------------------------
  [[nodiscard]] std::size_t in_flight() const noexcept { return q_.in_flight(); }
  [[nodiscard]] const ssi_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] Cs& selects() noexcept { return cs_; }
  [[nodiscard]] Dma& dma() noexcept { return dma_; }
  // The MSIZE the DMA path uses: 8 on a FIFO of 32 or more, 4 on 16 or more, else 1.
  [[nodiscard]] std::uint32_t dma_burst() const noexcept {
    const std::uint32_t d = tx_depth_ < rx_depth_ ? tx_depth_ : rx_depth_;
    return d >= 32 ? 8u : d >= 16 ? 4u : 1u;
  }

private:
  enum class phase : std::uint8_t { idle, setup, running, hold };
  void unbind(std::uint32_t cs) noexcept {
    if (cs < ssi_max_selects)
      bound_ &= ~(1u << cs);
  }
  std::uint32_t rd(std::uint32_t off) noexcept { return bus_.template read<std::uint32_t>(off); }
  void wr(std::uint32_t off, std::uint32_t v) noexcept {
    bus_.template write<std::uint32_t>(off, v);
  }
  [[nodiscard]] bool native(std::uint32_t cs) const noexcept { return cs < cfg_.native_selects; }
  [[nodiscard]] bool sticks(std::uint32_t reg, std::uint32_t v) noexcept;
  [[nodiscard]] std::uint32_t depth_of(std::uint32_t reg) noexcept;
  void drive_select(const spi::device_config& c, bool asserted) noexcept;

  io::result<bool> submit(slot& s, const detail::ssi_params& p) noexcept;
  bool start_next() noexcept;
  bool step() noexcept;
  bool step_running(time::instant now) noexcept;
  bool step_setup_dma(time::instant now) noexcept;
  bool step_running_dma(time::instant now) noexcept;
  [[nodiscard]] ssi_dma_start begin_dma() noexcept;
  void end_dma() noexcept;
  void feed(std::uint32_t room) noexcept;
  void drain(std::uint32_t n) noexcept;
  void update_mask() noexcept;
  void release() noexcept;
  bool complete(std::uint32_t transferred, spi::error e) noexcept;
  [[nodiscard]] spi::segment_kind kind_of(std::uint32_t word) const noexcept;
  [[nodiscard]] time::duration word_time() const noexcept;

  B bus_;
  Clock* clock_;
  ssi_config cfg_;
  Cs cs_;
  // The DMA path's state, with one: the active transaction runs on it (`on`); its chains are
  // done (`done`); a channel would not stop, so its lease stays (`quarantine`).
  struct dma_flags {
    bool on = false, done = false, quarantine = false;
  };
  struct no_dma_flags {};
  [[nodiscard]] bool dma_on() const noexcept {
    if constexpr (Dma::enabled)
      return dmas_.on;
    else
      return false;
  }
  [[no_unique_address]] Dma dma_;
  [[no_unique_address]] std::conditional_t<Dma::enabled, dma_flags, no_dma_flags> dmas_{};
  queue_type q_;
  std::uint32_t tx_depth_ = 0, rx_depth_ = 0, max_bits_ = 0; // from start(); 0: not started
  bool dfs32_ = false;
  std::uint32_t bound_ = 0;                               // a bit per chip select
  std::array<time::instant, ssi_max_selects> released_{}; // when each select was released
  // The active transaction: its slot, id and phase; its words, those written to DR and
  // those read back; the RXFTLR and IMR last written.
  slot* active_ = nullptr;
  io::op_id active_id_{};
  phase phase_ = phase::idle;
  std::uint32_t words_ = 0, sent_ = 0, got_ = 0, rx_tl_ = ~0u, mask_ = ~0u;
  // The transaction's bound, the next poll without interrupts, the end of a select time
  // (setup or hold), and when the queue's head may start (its select's idle time).
  time::instant deadline_{}, poll_due_{}, phase_due_{}, idle_until_{};
  ssi_stats stats_{};
};

} // namespace vtr::designware

#include <vtr/designware/detail/ssi.hpp>
