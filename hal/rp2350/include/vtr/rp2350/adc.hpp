// The RP2350's analogue-to-digital converter (datasheet 12.4) as decision 0099's
// adc::controller, for tasks: four inputs of the smaller package, on GPIO 26 to 29, and the chip's
// own temperature sensor.
//
//   rp2350::adc_block adc(registers(rp2350::base::adc), clock);
//   adc.start();                                   // the block is out of its reset
//   auto knob = adc.attach(0);                     // GPIO 26
//   const auto volts = co_await adc::read_volts(*knob);
//   ...                                            // adc.poll() in the loop
//
// **A read holds the core** for the 2 microseconds of its conversion and some six accesses to
// registers: an interrupt would cost more. `read_sum` converts up to 64 times in one go, which
// holds it for 130 and those accesses, and gives the sum: the mean of 16 has a quarter of the
// noise of one. A capture does not hold it: the converter paces itself, and its FIFO raises
// ADC_IRQ_FIFO (adc_interrupt_line).
//
// Requests are served one after the other, in the order in which they came: a read waits for the
// end of a capture before it. A capture that is stopped, or whose task has ended, writes nothing
// more into its buffer, and drops what the FIFO still has. So the buffer may be a local of the
// task that awaits it.
//
// Every wait has a bound. A conversion that does not end fails the request with `timeout`; the
// converter is switched off and on, and gets another chance with the next one. A capture waits for
// the time of 16 samples and `slack` until another one comes. The datasheet says of a sample that
// the converter flags that it is to be thrown away: `conversion`.
//
// **Without clk_adc there is no answer at all.** The block's registers lie behind a crossing into
// that clock: an access stalls, and after 65,535 cycles it ends in a bus fault (2.1.4). No driver
// can turn that into an error, so the program ends there as it ends after any other fault.
//
// What the datasheet leaves open, and what is assumed (nothing here has run on a chip):
//
//   what                              source              if it is otherwise
//   READY comes soon after EN         12.4.3.1 says to    start() is `timeout`, after 100,000
//                                     poll it, no time    looks
//   the sensor and the reference      no time given; a    the first temperatures after a start
//   settle within `settle`            Pico 2's filter is  are some degrees off
//                                     201 Ohm x 2.2 uF
//                                     = 0.44 ms
//   EN off and on revives a           not said            every later read is `timeout` too
//   converter that hangs
//   START_MANY cleared: at most one   12.4.3.2            its sample would be the next
//   more sample comes, within the                         request's: nothing begins for that
//   time of a conversion; READY may                       time, and then the FIFO is emptied
//   still be up when it begins
//   the crossing into clk_adc costs   2.1.4: additional   a read holds the core for longer
//   less than a conversion            cycles, no number   than its conversions
//
// The composition takes the block out of its reset, runs clk_adc at `adc_config::clock_hz`, makes
// the pins analogue (`adc_pad`, with function::null) and polls. The voltage at a pin stays below
// the chip's IO supply.
//
// Not here: round robin over several inputs, 8-bit samples, DMA; captures slower than 733 samples
// a second, which the divider does not reach (`unsupported`; a task that sleeps does them); the
// four further inputs of the larger package.
//
// The way of converting follows hal/rp1's adc.hpp, whose block is of the same family.
//
// Context: one core, and no interrupt handler.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <type_traits>
#include <utility>
#include <vtr/adc/adc.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/op_queue.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/rp2350.hpp>
#include <vtr/time/time.hpp>

namespace vtr::rp2350 {

// The ADC's registers (12.4.7, Tables 1174 to 1183).
namespace adc_regs {
inline constexpr std::uint32_t cs = 0x00, result = 0x04, fcs = 0x08, fifo = 0x0c, div = 0x10,
                               intr = 0x14, inte = 0x18, intf = 0x1c, ints = 0x20;
inline constexpr std::uint32_t cs_en = 1u << 0, cs_ts_en = 1u << 1, cs_start_once = 1u << 2,
                               cs_start_many = 1u << 3, cs_ready = 1u << 8, cs_err = 1u << 9,
                               cs_err_sticky = 1u << 10, cs_ainsel_shift = 12,
                               cs_ainsel_mask = 0xfu << 12, cs_rrobin_mask = 0x1ffu << 16;
// OVER and UNDER are cleared by writing one.
inline constexpr std::uint32_t fcs_en = 1u << 0, fcs_shift = 1u << 1, fcs_err = 1u << 2,
                               fcs_dreq_en = 1u << 3, fcs_empty = 1u << 8, fcs_full = 1u << 9,
                               fcs_under = 1u << 10, fcs_over = 1u << 11, fcs_level_shift = 16,
                               fcs_level_mask = 0xfu << 16, fcs_thresh_shift = 24;
inline constexpr std::uint32_t fifo_err = 1u << 15, fifo_code = 0xfff;
// While START_MANY is set, a conversion begins every 1 + INT + FRAC / 256 cycles, unless one still
// runs then; with 0 each begins when the one before it has ended (12.4.3.2).
inline constexpr std::uint32_t div_int_shift = 8, div_int_max = 0xffff;
inline constexpr std::uint32_t int_fifo = 1u << 0;
} // namespace adc_regs

inline constexpr unsigned adc_interrupt_line = 35;        // ADC_IRQ_FIFO (3.2)
inline constexpr std::uint32_t adc_inputs = 5;            // of the package with 60 pins
inline constexpr std::uint32_t adc_temperature_input = 4; // the sensor on the chip
inline constexpr std::uint8_t adc_bits = 12;
inline constexpr std::uint32_t adc_conversion_cycles = 96; // of clk_adc (12.4.3)
inline constexpr std::uint32_t adc_fifo_depth = 8;
inline constexpr std::uint32_t adc_most_in_a_sum = 64;
inline constexpr unsigned adc_first_pin = 26; // input 0

// A pin's pad while the converter reads it: no digital input and output (12.4.2), and no pull,
// which would move the voltage of a weak source.
inline constexpr pad_config adc_pad{.pull_mode = pull::none, .input = false, .output = false};

// The temperature of the chip in degrees Celsius, from the sum of `count` codes of its sensor
// (12.4.6): 27 - (V - 0.706) / 0.001721, V the mean of the codes' voltages. Both constants differ
// from chip to chip, and a reference that is wrong by 1 % moves it by 4 degrees.
[[nodiscard]] constexpr float adc_celsius(std::uint32_t sum, std::uint32_t count,
                                          std::uint32_t reference_uv) noexcept {
  // The mean in half steps, as adc::to_microvolts has them: the middle of a code's step.
  const auto half_steps = static_cast<float>(2 * sum + count) / static_cast<float>(count);
  const float volts = half_steps * static_cast<float>(reference_uv) / 8192e6f;
  return 27.0f - (volts - 0.706f) / 0.001721f;
}

// How the converter is wired; copied in.
struct adc_config {
  std::uint32_t reference_uv = 3'300'000;        // the voltage at ADC_AVDD
  std::uint32_t clock_hz = 48'000'000;           // clk_adc
  time::duration settle = time::milliseconds(3); // after the converter or its sensor went on
  time::duration slack = time::milliseconds(1);  // added to a capture's bound
  // Refuses a reference of 0 or above 4 V, no clock, a settling time below 0, and no slack.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return reference_uv > 0 && reference_uv <= 4'000'000 && clock_hz > 0 &&
           settle >= time::duration::zero() && slack > time::duration::zero();
  }
};

namespace detail {
// One request: a read (`samples` 0, `converts` times) or a capture, and what has come.
struct adc_payload {
  bool cancel = false;
  bool gap = false;
  std::uint32_t input = 0, converts = 0, samples = 0;
  std::uint32_t period = 0; // of a capture, in 256ths of a cycle
  std::uint32_t stored = 0, sum = 0;
};
struct adc_params {
  std::uint32_t input = 0, converts = 0, samples = 0, rate_hz = 0;
};
} // namespace detail

// See the top of this file. Neither copied nor moved: its channels point at it. `Bus` is a
// regs::bus over the ADC block; the clock outlives it. `Depth` requests wait at the most.
template <regs::bus Bus, class Clock, std::size_t Depth = 4>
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
    static table_type& table(adc_block& of) noexcept { return of.queue_.table(); }
    static io::result<bool> submit(adc_block& of, slot& op, const params_type& wanted) noexcept {
      return of.submit(op, wanted);
    }
    static void cancel(adc_block&, slot& op) noexcept { op.payload.cancel = true; }
    static result_type finish(adc_block&, slot& op) noexcept;
    static result_type fail(io::error why, vtr::lease&& buffer) noexcept;
  };

  // One input (an adc::channel). Move-only; its end frees the input. The block outlives it.
  class channel {
  public:
    channel() noexcept = default;
    channel(channel&& other) noexcept
        : of_(std::exchange(other.of_, nullptr)), input_(other.input_) {}
    channel& operator=(channel&& other) noexcept {
      if (this != &other) {
        release();
        of_ = std::exchange(other.of_, nullptr);
        input_ = other.input_;
      }
      return *this;
    }
    ~channel() { release(); }

    // These three panic for a channel without a block.
    io::slot_awaiter<ops<false>> read(io::cancel_token stop = {}) noexcept {
      return read_sum(1, stop);
    }
    // The sum of `count` codes, taken one after the other: 1 to adc_most_in_a_sum, or it is
    // invalid_argument. One failed conversion fails it.
    // A capture's rate: 733 to 500,000 samples a second, or it is unsupported. Between 495,000 and
    // 500,000 it is one of the two.
    io::slot_awaiter<ops<false>> read_sum(std::uint32_t count,
                                          io::cancel_token stop = {}) noexcept {
      return {block(), vtr::lease{}, {.input = input_, .converts = count}, stop};
    }
    io::slot_awaiter<ops<true>> capture(vtr::lease buffer, std::uint32_t samples,
                                        std::uint32_t rate_hz,
                                        io::cancel_token stop = {}) noexcept {
      return {block(),
              std::move(buffer),
              {.input = input_, .samples = samples, .rate_hz = rate_hz},
              stop};
    }
    [[nodiscard]] std::uint8_t bits() const noexcept { return adc_bits; }
    [[nodiscard]] std::uint32_t reference_uv() const noexcept {
      return of_ == nullptr ? 0 : of_->config_.reference_uv;
    }

  private:
    friend class adc_block;
    channel(adc_block* of, std::uint32_t input) noexcept : of_(of), input_(input) {}
    adc_block& block() const noexcept {
      if (of_ == nullptr)
        vtr::panic("rp2350: a read of an ADC channel that was moved from");
      return *of_;
    }
    void release() noexcept {
      if (of_ != nullptr)
        of_->bound_ &= ~(1u << input_);
      of_ = nullptr;
    }
    adc_block* of_ = nullptr;
    std::uint32_t input_ = 0;
  };
  using channel_type = channel;

  // Writes nothing.
  adc_block(Bus bus, Clock& clock, const adc_config& config = {}) noexcept
      : bus_(bus), clock_(&clock), config_(config) {}
  adc_block(const adc_block&) = delete;
  adc_block& operator=(const adc_block&) = delete;

  // Switches the converter on. `timeout` when it does not get ready; invalid_argument, and
  // nothing written, for a configuration that is not valid().
  [[nodiscard]] adc::result<void> start() noexcept;
  // Switches it and its sensor off, for the end of the program. A request that waits is not
  // resumed until the next start(), unless it is canceled; a capture that ran ends then with
  // `timeout`. Touches nothing before start().
  void stop() noexcept;
  // An input: invalid_argument past adc_inputs, in_use when it is taken, fault before start().
  // The temperature sensor's is switched on by it, and stays on.
  [[nodiscard]] adc::result<channel> attach(std::uint32_t input) noexcept;
  // The voltage at ADC_AVDD, as somebody has measured it: for every later read, of all inputs.
  void set_reference_uv(std::uint32_t microvolts) noexcept { config_.reference_uv = microvolts; }

  // An io::event_source: does the next read, or takes what the FIFO has of a capture. True when it
  // completed a request, of which it does one at a time.
  bool poll() noexcept;
  // When poll() has something to do without an interrupt; instant::max() for never, and
  // instant::min() for at once.
  [[nodiscard]] time::instant next_deadline() const noexcept;

private:
  [[nodiscard]] std::uint32_t get(std::uint32_t reg) noexcept {
    return bus_.template read<std::uint32_t>(reg);
  }
  void put(std::uint32_t reg, std::uint32_t value) noexcept {
    bus_.template write<std::uint32_t>(reg, value);
  }
  // CS with the converter idle.
  [[nodiscard]] std::uint32_t idle() const noexcept {
    return adc_regs::cs_en | (sensor_ ? adc_regs::cs_ts_en : 0u);
  }
  [[nodiscard]] static std::uint32_t level_of(std::uint32_t fcs) noexcept {
    return (fcs & adc_regs::fcs_level_mask) >> adc_regs::fcs_level_shift;
  }
  void set_fifo(std::uint32_t threshold) noexcept {
    put(adc_regs::fcs, adc_regs::fcs_en | adc_regs::fcs_err | adc_regs::fcs_over |
                           adc_regs::fcs_under | threshold << adc_regs::fcs_thresh_shift);
  }
  io::result<bool> submit(slot& op, const detail::adc_params& wanted) noexcept;
  bool make_ready(unsigned looks) noexcept;
  void revive() noexcept;
  adc::result<std::uint32_t> convert(const detail::adc_payload& op) noexcept;
  void begin_capture() noexcept;
  bool go_on() noexcept;
  void end_capture(adc::result<void> how) noexcept;
  static std::int64_t code_of(const adc::result<void>& how) noexcept {
    return how ? 0 : -static_cast<std::int64_t>(how.error());
  }

  Bus bus_;
  Clock* clock_;
  adc_config config_;
  queue_type queue_;
  std::uint32_t bound_ = 0; // a bit for each input that is taken
  bool started_ = false;
  bool sensor_ = false;       // TS_EN
  time::instant settled_{};   // no conversion before it
  slot* capture_ = nullptr;   // the one that runs
  io::op_id capture_id_{};    // of it
  time::duration patience_{}; // how long it waits for another sample
  time::instant deadline_{};  // for the next one
};

} // namespace vtr::rp2350

#include <vtr/rp2350/detail/adc_impl.hpp> // IWYU pragma: export
