// A general-purpose clock on a pin: one of the generators GP0 to GP2 and one of the pins it
// reaches, owned together (BCM2835 ARM Peripherals manual, 6.2 for the pins and 6.3 for the
// clocks; the generators themselves are cprman.hpp's).
//
//   gpclk_on(pin)          which generator a pin carries, and by which function
//   gpclk_peak_hz(...)     the highest frequency a MASH setting puts out (Table 6-32)
//   clock_output<B, Bank>  the output: start(source, hz, mash), stop()
//
// Order. The pin carries the clock only while the generator runs: start() programs the
// generator, waits until BUSY says that it runs, and then gives the pin its clock function;
// stop() makes the pin an input first. So no divider or source change shows on the pin.
//
// Limits (6.3), refused before anything is written: 125 MHz at the pin (less when it is
// loaded: "approximately"), and 25 MHz with MASH, whose output moves between several
// divisors: the limit is on the highest of them, not on the average that was asked for.
// They are compared in whole kHz: a PLL's rate is not a round number (PLLD's 500 MHz
// channel is 500,000,006 Hz), and a quarter of it is meant to pass.
// Table 6-32 and its example write the fraction as DIVF / 1024; DIVF has 12 bits (Table
// 6-35), and cprman.hpp divides by 4096.
//
// What is owned, and until when:
//   the pin        from construction to destruction. While stopped it is an input.
//   the generator  from a start() to the next stop() or to destruction. A generator that
//                  runs before the first start() belongs to somebody else (the Pi 3B's
//                  device tree gives GP2 on GPIO 43 to its Bluetooth chip's UART), and
//                  start() refuses it.
//   the rate       until the next start() or stop(). A source whose own rate changes
//                  carries the output with it.
// A generator that does not stop within cprman_max_polls polls leaves the pin an input, so
// nothing is driven, and the generator as it is: the next start() or stop() tries again,
// and the destructor gives up after the same bound.
//
// Context: one core, tasks only. The waits are a few cycles of the clock put out, spent
// polling; a slow output's stop takes one of its periods.
#pragma once

#include <cstdint>
#include <optional>
#include <utility>
#include <vtr/bcm2835/cprman.hpp>
#include <vtr/bcm2835/error.hpp>
#include <vtr/bcm2835/gpio.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/gpio/gpio.hpp>

namespace vtr::bcm2835 {

inline constexpr std::uint64_t gpclk_max_hz = 125'000'000;     // at the pin, 1.2 V (6.3)
inline constexpr std::uint64_t gpclk_mash_max_hz = 25'000'000; // with MASH 1 to 3 (6.3)

// A pin's clock: GPCLK `index` through `function`.
struct gpclk_pin {
  std::uint8_t index;
  gpio_function function;
};

// The clock pin `pin` can carry (6.2's table), or nothing.
[[nodiscard]] constexpr std::optional<gpclk_pin> gpclk_on(std::uint32_t pin) noexcept {
  switch (pin) {
  case 4:
  case 32:
  case 34:
    return gpclk_pin{0, gpio_function::alt0};
  case 20:
    return gpclk_pin{0, gpio_function::alt5};
  case 5:
  case 42:
  case 44:
    return gpclk_pin{1, gpio_function::alt0};
  case 21:
    return gpclk_pin{1, gpio_function::alt5};
  case 6:
  case 43:
    return gpclk_pin{2, gpio_function::alt0};
  default:
    return std::nullopt;
  }
}

// The highest frequency the generator puts out of `source_hz` with a divisor (12.12, not
// under the MASH setting's minimum) and MASH `mash`: Table 6-32's source / DIVI, or with
// two and three stages source / (DIVI - 1) and source / (DIVI - 3).
[[nodiscard]] constexpr std::uint64_t gpclk_peak_hz(std::uint64_t source_hz, std::uint32_t divisor,
                                                    std::uint8_t mash) noexcept {
  const std::uint32_t below = mash == 3 ? 3 : mash == 2 ? 1 : 0;
  return source_hz / ((divisor >> 12) - below);
}

// Throws what a clock_error is: `invalid_argument` or `state_conflict` for a refusal,
// `io_failure` (`stuck`) for a generator that did not stop.
[[noreturn]] inline void raise_clock(clock_error code) {
  switch (code) {
  case clock_error::out_of_range:
    raise<invalid_argument>(error::bad_rate);
  case clock_error::no_source:
    raise<state_conflict>(error::no_source);
  case clock_error::busy:
    raise<io_failure>(error::stuck);
  default:
    raise<invalid_argument>(error::bad_config);
  }
}

// One clock output (see the header comment). Neither copied nor moved. `clocks` and `bank`
// must outlive it.
template <regs::bus B, class Bank>
class clock_output {
public:
  // Claims the pin and makes it an input. Throws: `invalid_argument` (`bad_pin`) for a pin
  // without a clock; `state_conflict` (`in_use`) for one that is taken.
  clock_output(cprman<B>& clocks, Bank& bank, std::uint32_t pin)
      : clocks_(&clocks), bank_(&bank), route_(route_of(pin)), pin_(claim(bank, pin)) {
    park();
  }
  clock_output(const clock_output&) = delete;
  clock_output& operator=(const clock_output&) = delete;
  ~clock_output() {
    park();
    if (owned_)
      (void)clocks_->stop(generator());
  }

  // Runs the generator at the nearest rate to `hz` its divisor reaches from `source` and
  // puts it on the pin; the rate it runs at (with MASH, the average). An output that is
  // running stops first.
  // Throws: `invalid_argument` (`bad_rate`, `too_fast`, or `bad_config` for a source or
  // MASH there is not) and `state_conflict` (`no_source`; `in_use` when somebody else runs
  // the generator) with the output as it was; `io_failure` (`stuck`) when the generator
  // does not stop or does not run, with the pin an input.
  std::uint64_t start(clock_source source, std::uint32_t hz, std::uint8_t mash = 0) {
    const clock_desc& gen = generator();
    const std::uint64_t source_hz = clocks_->source_rate(source, gen.parents);
    const auto divisor = cprman<B>::divisor_for(gen, source_hz, hz, mash);
    if (!divisor)
      raise_clock(divisor.error());
    if (gpclk_peak_hz(source_hz, *divisor, mash) / 1000 >
        (mash == 0 ? gpclk_max_hz : gpclk_mash_max_hz) / 1000)
      raise<invalid_argument>(error::too_fast);
    if (const clock_state now = clocks_->state(gen); !owned_ && (now.enabled || now.busy))
      raise<state_conflict>(error::in_use);
    park();
    owned_ = true;
    rate_hz_ = 0;
    const auto rate = clocks_->set_rate(gen, source, hz, mash);
    if (!rate)
      raise_clock(rate.error());
    if (!runs()) {
      owned_ = !clocks_->stop(gen);
      raise<io_failure>(error::stuck);
    }
    (void)bank_->select(pin_.index(), route_.function);
    rate_hz_ = *rate;
    return rate_hz_;
  }

  // Makes the pin an input and stops the generator; nothing when it is stopped.
  // Throws: `io_failure` (`stuck`) when the generator does not stop, with the pin an input.
  void stop() {
    park();
    rate_hz_ = 0;
    if (!owned_)
      return;
    if (const auto stopped = clocks_->stop(generator()); !stopped)
      raise_clock(stopped.error());
    owned_ = false;
  }

  // The rate the last start() returned; 0 when stopped.
  [[nodiscard]] std::uint64_t rate_hz() const noexcept { return rate_hz_; }
  // Which GPCLK the pin carries.
  [[nodiscard]] unsigned index() const noexcept { return route_.index; }

private:
  using pin_type = typename Bank::template pin<gpio::dynamic_index>;

  static gpclk_pin route_of(std::uint32_t pin) {
    const auto route = gpclk_on(pin);
    if (!route)
      raise<invalid_argument>(error::bad_pin);
    return *route;
  }
  static pin_type claim(Bank& bank, std::uint32_t pin) {
    auto taken = bank.take_gpio(pin);
    if (!taken)
      raise<state_conflict>(error::in_use);
    return std::move(*taken);
  }
  [[nodiscard]] const clock_desc& generator() const noexcept {
    return route_.index == 0 ? clocks::gp0 : route_.index == 1 ? clocks::gp1 : clocks::gp2;
  }
  void park() noexcept { (void)bank_->select(pin_.index(), gpio_function::input); }
  bool runs() noexcept {
    for (unsigned i = 0; i < cprman_max_polls; ++i)
      if (clocks_->state(generator()).busy)
        return true;
    return false;
  }

  cprman<B>* clocks_;
  Bank* bank_;
  gpclk_pin route_;
  pin_type pin_;
  bool owned_ = false; // the generator is this output's: started here and not known stopped
  std::uint64_t rate_hz_ = 0;
};

} // namespace vtr::bcm2835
