// RP1's ADC and its temperature sensor as decision 0099's adc::controller, on a claimed
// block of the endpoint layer (rp1.hpp). The RP1 datasheet gives the block's base (Table 1:
// 0x400c_8000), its interrupt (Table 2: source 52) and its clock (clk_adc, 2.5), and no
// registers; the layout here is the RP2040's ADC (RP2040 datasheet 4.9.6), unverified for
// RP1: a 12-bit SAR converter, inputs 0 to 3 external and 4 the temperature sensor, a
// conversion taking adc_conversion_cycles of clk_adc, a FIFO of adc_fifo_depth entries with
// an error flag each, and a 24.8 divider pacing free-running conversions.
//
// What it gives:
//   adc_block<W, Clock>   the controller on one claimed block: start(), attach(n) (an
//                         adc::channel), poll() (an io::event_source), next_due(), route()
//   adc_temperature_millicelsius(code, reference_uv)   the sensor's code as a temperature
//
// How it converts. Every conversion is taken from the FIFO, never by polling CS: RP1 3.3.1.1
// warns that a poll of a block's status is a PCIe round trip that slows RIO, so a poll
// reads FCS and the entries it says are there, and the source (FIFO level at or above
// THRESH 1, INTE.FIFO) wakes poll() when `interrupts` is set.
//  - A read writes CS with AINSEL and START_ONCE (TS_EN with it for input 4); its entry is
//    the code. ERR on the entry is adc::error::conversion.
//  - A capture writes DIV for the rate and CS with START_MANY, and appends each entry; FCS.OVER
//    (the FIFO overflowed: poll() came late) is cleared and the capture's discontinuity
//    set. An entry with ERR stops it with conversion. At its last sample, on a cancel, an
//    error or its bound, START_MANY is cleared, and the next operation starts one
//    conversion time later with the FIFO drained, so a conversion in flight never lands in
//    another operation.
// Bounds: a read, `conversion_bound`; a capture, twice its samples' periods plus `slack`.
// Past it the operation fails with timeout (clk_adc stopped, a converter that never
// finishes).
//
// Errors (decision 0096 item 4: outcomes are values): start() is invalid_argument for a
// block that is not the ADC or a config valid() refuses, unsupported while clk_adc's rate is
// not known (0: the composition sets it with chip::set_clock_hz once it programs the
// generator; its default is not public) or is below adc_conversion_cycles x 1 kHz, fault
// when CS reads all ones; attach() is fault before start(); a capture rate is unsupported
// faster than one conversion or slower than DIV reaches; a register reading all ones while
// an operation runs fails it with fault.
//
// The temperature: adc_temperature_millicelsius follows RP2040 datasheet 4.9.5, T = 27 -
// (V - 0.706) / 0.001721 with V = code x reference / 4096 (unverified for RP1's sensor:
// its constants are the RP2040's typical values, uncalibrated).
//
// Not offered: RROBIN, SHIFT, DREQ and DMA captures (adc::capture's buffer is filled by
// poll()). Context: one core, as gpio.hpp.
#pragma once

#include <array>
#include <cstdint>
#include <type_traits>
#include <utility>
#include <vtr/adc/adc.hpp>
#include <vtr/io/op_queue.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/rp1/rp1.hpp>
#include <vtr/time/time.hpp>

namespace vtr::rp1 {

// The ADC's registers and fields (unverified: RP2040 datasheet 4.9.6, Tables 557 to 566).
namespace adc_regs {
inline constexpr std::uint32_t cs = 0x00, result = 0x04, fcs = 0x08, fifo = 0x0c, div = 0x10,
                               intr = 0x14, inte = 0x18, intf = 0x1c, ints = 0x20;
// CS: EN, TS_EN, START_ONCE, START_MANY, READY, ERR, ERR_STICKY (write one to clear), AINSEL
// 14:12, RROBIN 20:16.
inline constexpr std::uint32_t cs_en = 1u << 0, cs_ts_en = 1u << 1, cs_start_once = 1u << 2,
                               cs_start_many = 1u << 3, cs_ready = 1u << 8, cs_err = 1u << 9,
                               cs_err_sticky = 1u << 10, cs_ainsel_shift = 12,
                               cs_ainsel_mask = 0x7u << 12, cs_rrobin_mask = 0x1fu << 16;
// FCS: EN, SHIFT, ERR, DREQ_EN, EMPTY, FULL, UNDER and OVER (write one to clear), LEVEL
// 19:16, THRESH 27:24.
inline constexpr std::uint32_t fcs_en = 1u << 0, fcs_shift = 1u << 1, fcs_err = 1u << 2,
                               fcs_dreq_en = 1u << 3, fcs_empty = 1u << 8, fcs_full = 1u << 9,
                               fcs_under = 1u << 10, fcs_over = 1u << 11, fcs_level_shift = 16,
                               fcs_level_mask = 0xfu << 16, fcs_thresh_shift = 24,
                               fcs_thresh_mask = 0xfu << 24;
// FIFO: the entry's ERR (with FCS.ERR) and its code.
inline constexpr std::uint32_t fifo_err = 1u << 15, fifo_code = 0xfff;
// DIV: INT 23:8, FRAC 7:0; free-running conversions start every 1 + INT + FRAC / 256 cycles.
inline constexpr std::uint32_t div_int_max = 0xffff;
// INTR, INTE, INTF, INTS: FIFO (the FIFO's level at or above THRESH).
inline constexpr std::uint32_t int_fifo = 1u << 0;
} // namespace adc_regs

inline constexpr std::uint32_t adc_inputs = 5;            // RP2040 4.9.1 (unverified)
inline constexpr std::uint32_t adc_temperature_input = 4; // the sensor
inline constexpr std::uint8_t adc_bits = 12;
inline constexpr std::uint32_t adc_conversion_cycles = 96; // unverified: RP2040 4.9.2
inline constexpr std::uint32_t adc_fifo_depth = 4;         // unverified: RP2040 4.9.2.4

// Whether `id` is the ADC.
[[nodiscard]] constexpr bool is_adc(block_id id) noexcept { return id == block_id::adc; }

// The temperature sensor's code as milli-degrees Celsius, rounded to the nearest, a half
// away from zero (see the header comment for the formula and its source).
[[nodiscard]] constexpr std::int32_t
adc_temperature_millicelsius(std::uint32_t code, std::uint32_t reference_uv) noexcept {
  // T_mC = 27000 - (code x ref / 4096 - 706000) x 1000 / 1721, over one denominator.
  constexpr std::int64_t den = 1721 * 4096;
  const std::int64_t num =
      (std::int64_t{code} * reference_uv - std::int64_t{706'000} * 4096) * 1000; // µV x 4096
  const std::int64_t q = num >= 0 ? (num + den / 2) / den : -((-num + den / 2) / den);
  return static_cast<std::int32_t>(27'000 - q);
}

// A controller's configuration; copied in.
struct adc_config {
  std::uint32_t reference_uv = 3'300'000; // unverified: the reference RP1's ADC is wired to
  time::duration conversion_bound = time::milliseconds(1); // a read
  time::duration slack = time::milliseconds(1);            // added to a capture's bound
  bool interrupts = false; // INTE.FIFO while an operation runs: the source wakes poll()
  // Refuses a reference of 0 or above 5 V, and a bound or slack that is not positive.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return reference_uv > 0 && reference_uv <= 5'000'000 &&
           conversion_bound > time::duration::zero() && slack > time::duration::zero();
  }
};

// What the controller counted since it was built.
struct adc_stats {
  std::uint64_t timeouts = 0;  // operations failed by a bound
  std::uint64_t overflows = 0; // FCS.OVER seen (samples lost)
  std::uint64_t gone = 0;      // register reads of all ones
};

namespace detail {
// One request: a read (samples 0) or a capture, and what has moved.
struct adc_payload {
  bool cancel = false;
  std::uint32_t input = 0, samples = 0, div = 0;
  std::uint32_t stored = 0, code = 0;
  bool gap = false;
};
struct adc_params {
  std::uint32_t input = 0, samples = 0, rate_hz = 0;
};
} // namespace detail

// The ADC block (see the header comment). Neither copied nor moved: its channels point at it.
// It keeps the block claimed; the chip and `clock` must outlive it.
template <window W, time::clock Clock, std::size_t Depth = 4>
class adc_block {
  using queue_type = io::op_queue<detail::adc_payload, Depth>;
  using slot = typename queue_type::slot;

public:
  // io::slot_awaiter's policies. For the awaiters only.
  template <bool Capture>
  struct ops {
    using backend_type = adc_block;
    using table_type = typename queue_type::table_type;
    using params_type = detail::adc_params;
    using result_type = std::conditional_t<Capture, adc::completion, adc::result<std::uint32_t>>;
    static table_type& table(adc_block& blk) noexcept { return blk.q_.table(); }
    static io::result<bool> submit(adc_block& blk, slot& op, const params_type& req) noexcept {
      return blk.submit(op, req, Capture);
    }
    static void cancel(adc_block&, slot& op) noexcept { op.payload.cancel = true; }
    static result_type finish(adc_block& blk, slot& op) noexcept;
    static result_type fail(io::error why, vtr::lease&& buffer) noexcept;
  };

  // One input (adc::channel). Move-only; destroying it frees the input.
  class channel {
  public:
    channel() noexcept = default;
    channel(channel&& other) noexcept : b_(std::exchange(other.b_, nullptr)), n_(other.n_) {}
    channel& operator=(channel&& other) noexcept {
      if (this != &other) {
        reset();
        b_ = std::exchange(other.b_, nullptr);
        n_ = other.n_;
      }
      return *this;
    }
    channel(const channel&) = delete;
    channel& operator=(const channel&) = delete;
    ~channel() { reset(); }

    io::slot_awaiter<ops<false>> read(io::cancel_token cancel = {}) noexcept {
      return {*b_, vtr::lease{}, {n_, 0, 0}, cancel};
    }
    io::slot_awaiter<ops<true>> capture(vtr::lease buffer, std::uint32_t samples,
                                        std::uint32_t rate_hz,
                                        io::cancel_token cancel = {}) noexcept {
      return {*b_, std::move(buffer), {n_, samples, rate_hz}, cancel};
    }
    [[nodiscard]] std::uint8_t bits() const noexcept { return adc_bits; }
    [[nodiscard]] std::uint32_t reference_uv() const noexcept {
      return b_ == nullptr ? 0 : b_->cfg_.reference_uv;
    }
    [[nodiscard]] std::uint32_t index() const noexcept { return n_; }

  private:
    friend class adc_block;
    channel(adc_block* b, std::uint32_t n) noexcept : b_(b), n_(n) {}
    void reset() noexcept {
      if (b_ != nullptr)
        b_->bound_ &= ~(1u << n_);
      b_ = nullptr;
    }
    adc_block* b_ = nullptr;
    std::uint32_t n_ = 0;
  };
  using channel_type = channel;

  // Nothing is written until start().
  adc_block(peripheral<W>&& block, Clock& clock, const adc_config& config = {}) noexcept
      : p_(std::move(block)), clock_(&clock), cfg_(config) {}
  adc_block(const adc_block&) = delete;
  adc_block& operator=(const adc_block&) = delete;

  // Enables the converter and its FIFO (THRESH 1, ERR on), drains the FIFO, masks the
  // interrupt. Errors in the header comment; the first two before any access. It may be
  // called again: in_use, with nothing touched, while a read or a capture is queued or
  // running; otherwise bound channels stay bound, and fail (fault) until it succeeds.
  [[nodiscard]] adc::result<void> start() noexcept;
  [[nodiscard]] bool started() const noexcept { return started_; }
  // Binds input n: invalid_argument past adc_inputs, in_use when bound, fault before start().
  [[nodiscard]] adc::result<channel> attach(std::uint32_t input) noexcept;

  // --- io::event_source ---------------------------------------------------------------------
  // Completes canceled queued operations, starts the next, takes what the FIFO holds for the
  // running one, then acknowledges the block's source. True if it completed one.
  bool poll() noexcept;
  // When poll() must run again at the latest (instant::max() when nothing waits).
  [[nodiscard]] time::instant next_due() const noexcept;
  // peripheral::route for the block's source.
  template <class L>
  result<void> route(const L& lines, unsigned line) noexcept {
    return p_.route(0, lines, line);
  }

  [[nodiscard]] const peripheral<W>& block() const noexcept { return p_; }
  [[nodiscard]] const adc_stats& stats() const noexcept { return stats_; }

private:
  std::uint32_t rd(std::uint32_t off) noexcept {
    return p_.registers().template read<std::uint32_t>(off);
  }
  void wr(std::uint32_t off, std::uint32_t v) noexcept {
    p_.registers().template write<std::uint32_t>(off, v);
  }
  // A conversion's time and a capture's period (DIV's cycles) at clk_adc.
  [[nodiscard]] time::duration cycles(std::uint64_t cycles_x256) const noexcept;
  io::result<bool> submit(slot& op, const detail::adc_params& req, bool capture) noexcept;
  void begin(slot& op, io::op_id id, time::instant now) noexcept;
  bool step(time::instant now) noexcept;
  void drain() noexcept;
  void finish(std::int64_t result, time::instant now) noexcept;

  peripheral<W> p_; // the claim
  Clock* clock_;
  adc_config cfg_;
  queue_type q_;
  std::uint32_t bound_ = 0; // a bit per attached input
  bool started_ = false;
  // The running operation: its slot and id, its bound, when poll() must look next.
  slot* active_ = nullptr;
  io::op_id active_id_{};
  time::instant deadline_{}, look_{};
  time::instant quiet_until_{}; // a stopped capture's last conversion has landed by then
  adc_stats stats_{};
};

} // namespace vtr::rp1

#include <vtr/rp1/detail/adc.hpp>
