// A register model of DW_apb_i2s (i2s.hpp's registers; the same unverified sources: Linux's
// sound/soc/dwc driver and RP1 Peripherals 3.7), channel 0 only, with its frame clock in
// virtual time, playing into an i2s::sim::sink and capturing from an i2s::sim::source. Used by
// designware_i2s_test directly and, behind RP1's endpoint model, by rp1_i2s_test. Not for
// images. The bodies are in detail/i2s_model.hpp.
//
// Modelled: IER, IRER, ITER, CER, CCR's WSS, TER0, RER0, TCR0 and RCR0's WLEN, TFCR0 and RFCR0
// (3:0), IMR0 (a set bit masks the line), ISR0 with TXFE (TX FIFO at or below TFCR) and RXDA
// (RX FIFO above RFCR) as levels and TXFO and RXFO latched until TOR0 or ROR0 is read; TXFFR,
// RXFFR, TFF0 and RFF0 (a write of 1 empties the FIFO); the FIFOs of `2 << depth_code` stereo
// entries, LTHR then RTHR pushing one and LRBR then RRBR popping one; COMP_PARAM_1 and
// COMP_PARAM_2 from `options`; the interrupt output (`on_irq`). Frames: in a master build
// the frame clock runs while IER and CER are set, a frame lasting 2 x WSS clocks of
// `clock_hz`, from the CER write; in a slave build the far end's (`far_rate` frames a second,
// 0: no clock) from time zero. At each frame boundary, with IER, ITER and TER0 set, a frame
// leaves the TX FIFO for the sink (its samples sign-extended from WLEN), or silence when it is
// empty; with IER, IRER and RER0 set, the source's next frame enters the RX FIFO (masked to
// WLEN), or is dropped with RXFO when it is full.
// Not modelled: channels 1 to 3, SCLKG gating, the left/right phase within a frame (a frame is
// a unit), DMA, COMP_VERSION and COMP_TYPE's meaning (constants).
// Misuse counted: `lost_writes` (LTHR or RTHR with IER or TER0 clear), `tx_over` (a write to
// a full FIFO, also latching TXFO), `rx_under` (LRBR or RRBR of an empty FIFO), `order` (RTHR
// with no LTHR before it, LTHR twice, RRBR with no LRBR), `config_live` (CCR while the clock
// runs, TCR0 while the transmitter runs, RCR0 while the receiver runs), `unknown`, `widths`.
// Faults: `stall` (the frame clock stops until ITER or IRER is written 0), `txfo_next` (the next
// frame pushed latches TXFO as well), `gone` (every read is all ones).
#pragma once

#include <array>
#include <cstdint>
#include <vtr/designware/i2s.hpp>
#include <vtr/designware/testing/vclock.hpp>
#include <vtr/i2s/sim.hpp>
#include <vtr/time/time.hpp>

namespace vtr::designware::testing {

// One DW_apb_i2s block and its far end (see the header comment).
class i2s_model {
public:
  // The block's build parameters (COMP_PARAM_1 and COMP_PARAM_2).
  struct options {
    std::uint32_t clock_hz = 1'536'000; // i2s_sclk in a master build: 48 kHz of 16-bit slots
    std::uint32_t depth_code = 3;       // FIFO_DEPTH_GLOBAL: 2 << 3 = 16 entries
    std::uint32_t apb_code = 2;         // APB_DATA_WIDTH: 32 bits
    bool master = true, tx = true, rx = true;
    std::uint32_t tx_size_code = 4, rx_size_code = 4; // 32-bit words
  };
  i2s_model() : i2s_model(options{}) {}
  explicit i2s_model(const options& opts) : o_(opts) {}
  i2s_model(const i2s_model&) = delete;
  i2s_model& operator=(const i2s_model&) = delete;

  // --- the test's side ------------------------------------------------------------------
  // The far end: `to` hears what is played, `from` sends what is captured; both outlive
  // the model.
  void connect(i2s::sim::sink* to, i2s::sim::source* from) noexcept {
    sink_ = to;
    source_ = from;
  }
  // The far end's frame clock in a slave build, frames a second (0: none).
  void set_far_rate(std::uint32_t rate) noexcept;
  [[nodiscard]] time::instant next_due() const noexcept;
  // Runs the frame clock up to `until` and sets the clock there.
  void advance_to(time::instant until) noexcept;
  // The duration of one frame at the clock running now (or that would run).
  [[nodiscard]] time::duration frame_time() const noexcept;
  [[nodiscard]] bool irq() const noexcept { return irq_; }
  [[nodiscard]] std::uint32_t depth() const noexcept { return 2u << (o_.depth_code & 3u); }
  [[nodiscard]] std::uint32_t tx_level() const noexcept { return tx_.count; }
  [[nodiscard]] std::uint32_t rx_level() const noexcept { return rx_.count; }
  [[nodiscard]] bool clock_running() const noexcept { return running(); }
  [[nodiscard]] unsigned violations() const noexcept {
    return lost_writes + tx_over + rx_under + order + config_live + unknown + widths;
  }

  vclock clock;
  void (*on_irq)(void* ctx, bool level) = nullptr;
  void* hook_ctx = nullptr;
  bool stall = false, txfo_next = false, gone = false;

  unsigned lost_writes = 0, tx_over = 0, rx_under = 0, order = 0, config_live = 0, unknown = 0,
           widths = 0;
  std::uint64_t frames_played = 0, silence_frames = 0, frames_captured = 0, dropped_frames = 0;
  std::uint64_t imr_writes = 0; // IMR0 writes, to show the mask follows the stream
  std::uint32_t ier = 0, irer = 0, iter = 0, cer = 0, ccr = 0, ter = 0, rer = 0, tcr = 0, rcr = 0,
                imr = 0, tfcr = 0, rfcr = 0;

  // --- the block's side -----------------------------------------------------------------
  std::uint32_t read(std::uint32_t off) noexcept;
  void write(std::uint32_t off, std::uint32_t value) noexcept;

  // The model as a regs::bus; an access of another width is counted in `widths`.
  class bus {
  public:
    explicit bus(i2s_model& model) noexcept : m_(&model) {}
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
    i2s_model* m_;
  };

private:
  // A FIFO of stereo entries.
  struct fifo {
    std::array<std::uint32_t, 32> left{}, right{};
    std::uint32_t head = 0, count = 0;
    void push(std::uint32_t l_word, std::uint32_t r_word) noexcept {
      const std::uint32_t at = (head + count) % 32;
      left[at] = l_word;
      right[at] = r_word;
      ++count;
    }
    void pop() noexcept {
      head = (head + 1) % 32;
      --count;
    }
    void clear() noexcept { head = count = 0; }
  };

  [[nodiscard]] bool clock_source() const noexcept {
    return o_.master ? (ier & cer & 1u) != 0 : far_rate_ != 0;
  }
  [[nodiscard]] bool tx_enabled() const noexcept { return (ier & iter & ter & 1u) != 0; }
  [[nodiscard]] bool rx_enabled() const noexcept { return (ier & irer & rer & 1u) != 0; }
  [[nodiscard]] bool running() const noexcept { return clock_source() && !stall; }
  [[nodiscard]] std::uint32_t isr() const noexcept;
  [[nodiscard]] time::instant boundary(std::uint64_t k) const noexcept;
  void period(std::uint64_t& out_num, std::uint64_t& out_den) const noexcept;
  void align() noexcept;
  void tick() noexcept;
  void update_irq() noexcept;

  options o_;
  i2s::sim::sink* sink_ = nullptr;
  i2s::sim::source* source_ = nullptr;
  fifo tx_, rx_;
  std::uint32_t pending_left_ = 0; // LTHR written, awaiting RTHR
  bool has_left_ = false, read_left_ = false, txfo_ = false, rxfo_ = false, irq_ = false;
  std::uint32_t far_rate_ = 0;
  // The frame clock: boundaries at origin_ + k x the period; next_ is the next k. clocked_
  // says whether it ran at the last align().
  time::instant origin_{};
  std::uint64_t next_ = 1;
  bool clocked_ = false;
};

} // namespace vtr::designware::testing

#include <vtr/designware/detail/i2s_model.hpp>
