// Voltages and the chip's temperature, for a Pico 2 program's tasks: `adc<26>` and `temperature`
// (decision 0276).
//
//   static pico::computer computer(pico::adc<26>, pico::temperature);
//   auto [knob, inside] = computer.start();
//   const auto volts = co_await vtr::adc::read_volts(knob);     // or adc::measure, for a series
//   const auto degrees = co_await inside.read_celsius();
//
// Both give a value or an adc::error, whose words `describe` has.
//
// **The voltage lies between 0 and 3.3 V: 5 V at one of these pins can destroy the chip.** Three
// pins can measure: GPIO 26, 27 and 28. GPIO 29 is on the board, and has a third of the voltage at
// VSYS, the board's supply. A knob is a potentiometer of about 10 kOhm between 3V3 and AGND, its
// middle at the pin.
//
// `adc::measure` takes 733 to 500,000 readings a second. Another rate is adc::error::unsupported:
// for a slower one, read a voltage and let the task sleep. Its `samples` may be a local of the
// task.
//
// **The temperature is that of the chip**, which is warmer than the room, and no thermometer:
// it can be wrong by some degrees, always to the same side on one board. It shows well that
// something gets warmer.
//
// How exact it is. The chip compares with its own supply, which a Pico 2 filters from its 3.3 V
// through 201 Ohm. The converter draws about 150 microamperes through them, so its reference is
// about 3.27 V, and that is assumed (adc_reference_volts). With `temperature` in the list the
// sensor draws 40 more, and 3.262 V are. It differs from board to board. Who has a meter measures
// pin 35, ADC_VREF, against AGND, while the program runs, and says it once, for all inputs:
//
//   knob.set_reference(3.262f);
//
// or connects a better reference to that pin and says that one's. One percent of it is one percent
// of each voltage, and 4 degrees. A single reading trembles by some millivolts. `output<23, high>`
// in the list keeps the board's regulator from its power saving, which makes the supply calmer and
// takes more current.
//
// The first reading comes 3 milliseconds after start(), when the reference is steady. Each other
// one holds the core for some 3 microseconds, the temperature's for some 40: 2 for each conversion,
// and what the converter's registers take, which the data sheet does not say.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <utility>
#include <vtr/adc/adc.hpp>
#include <vtr/adc/volts.hpp> // IWYU pragma: export
#include <vtr/core/failure.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pico2/basic_computer.hpp>
#include <vtr/pico2/parts.hpp>
#include <vtr/pico2/start_error.hpp>
#include <vtr/rp2350/adc.hpp>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/rp2350.hpp>
#include <vtr/rp2350/timer.hpp>
#include <vtr/rp2350/timer_clock.hpp>

namespace vtr::pico2 {

// What computer::start() throws for an input or the temperature (start_error.hpp).
enum class adc_error : std::uint8_t { silent = 9 };
constexpr auto errors_of(adc_error) noexcept {
  return vtr::list_errors<adc_error>(
      "pico2 adc", {{adc_error::silent, "the analogue-to-digital converter does not get ready"}});
}

// What a Pico 2's converter compares with, until a program says what it has measured: 3.3 V less
// 150 microamperes through 201 Ohm (its data sheet, 5.3), and less 40 more while the temperature
// sensor is on (the RP2350's data sheet, 12.4.6).
inline constexpr float adc_reference_volts = 3.27f, adc_reference_with_temperature = 3.262f;

namespace detail {
[[nodiscard]] constexpr std::uint32_t microvolts_of(float volts) noexcept {
  return static_cast<std::uint32_t>(volts * 1e6f + 0.5f);
}

template <class Chip>
using adc_registers = typename Chip::registers;

// The converter, for the parts that are its inputs.
template <class Chip>
class adc_converter {
  using clock_type = rp2350::timer_clock<adc_registers<Chip>>;

public:
  // A place for each input, when a task reads each of them at the same moment, and three more.
  static constexpr std::size_t requests = 8;
  using block_type = rp2350::adc_block<adc_registers<Chip>, clock_type, requests>;

  explicit adc_converter(const Chip& chip) noexcept
      : clock_(rp2350::timer<adc_registers<Chip>>(chip.at(rp2350::base::timer0)), 1'000'000),
        block_(chip.at(rp2350::base::adc), clock_,
               {.reference_uv = microvolts_of(adc_reference_volts)}) {}

  // An input, once start() has the block out of its reset. The first call switches it on.
  typename block_type::channel attach(std::uint32_t input) {
    if (!on_ && !block_.start())
      refuse(adc_error::silent);
    on_ = true;
    auto channel = block_.attach(input);
    if (!channel) // the list has each input once
      vtr::panic("pico2: an input of the converter that is taken");
    if (input == rp2350::adc_temperature_input && !measured_)
      block_.set_reference_uv(microvolts_of(adc_reference_with_temperature));
    return *std::move(channel);
  }
  void set_reference(float volts) noexcept {
    if (!(volts > 0 && volts < 4))
      vtr::panic("pico2: the converter's reference is a voltage between 0 and 3.3 V");
    block_.set_reference_uv(microvolts_of(volts));
    measured_ = true;
  }

  bool poll() noexcept { return block_.poll(); }
  [[nodiscard]] time::instant next_deadline() const noexcept { return block_.next_deadline(); }
  void stop() noexcept {
    block_.stop();
    on_ = false;
  }

private:
  clock_type clock_;
  block_type block_;
  bool on_ = false;
  bool measured_ = false; // the program has said the reference
};

// A part that is an input of the converter.
template <class Chip, std::uint32_t Input>
class adc_part : public adc_converter<Chip>::block_type::channel {
  using channel = typename adc_converter<Chip>::block_type::channel;

public:
  // The converter's reference in volts, of all inputs (the header comment). Panics for one that
  // cannot be.
  void set_reference(float volts) noexcept { of_->set_reference(volts); }

  // For the computer only (parts.hpp).
  static void first() noexcept {}
  template <class... Wires>
  void start(basic_computer<Chip, Wires...>& computer) {
    of_ = &computer.template common<adc_converter<Chip>>();
    static_cast<channel&>(*this) = of_->attach(Input);
  }
  static bool poll() noexcept { return false; } // its converter does it
  void stop() noexcept { static_cast<channel&>(*this) = channel(); }

private:
  adc_converter<Chip>* of_ = nullptr;
};

struct adc_wiring : wiring {
  static constexpr std::uint32_t shared = rp2350::reset_bit(rp2350::block_reset::adc);
  static constexpr std::uint64_t interrupts = std::uint64_t{1} << rp2350::adc_interrupt_line;
  template <class Chip>
  using common = adc_converter<Chip>;
};

// How many conversions one temperature is the mean of: it trembles by a quarter of what one does,
// which is some tenths of a degree.
inline constexpr std::uint32_t temperature_converts = 16;

// `Sum` is the converter's operation.
template <class Sum>
class [[nodiscard]] celsius_awaiter {
public:
  template <class Input>
  celsius_awaiter(Input& input, io::cancel_token stop) noexcept
      : sum_(input.read_sum(temperature_converts, stop)), reference_uv_(input.reference_uv()) {}
  celsius_awaiter(const celsius_awaiter&) = delete;
  celsius_awaiter& operator=(const celsius_awaiter&) = delete;
  bool await_ready() noexcept { return sum_.await_ready(); }
  bool await_suspend(std::coroutine_handle<> waiter) noexcept { return sum_.await_suspend(waiter); }
  adc::result<float> await_resume() noexcept {
    const auto sum = sum_.await_resume();
    if (!sum)
      return std::unexpected(sum.error());
    return rp2350::adc_celsius(*sum, temperature_converts, reference_uv_);
  }

private:
  Sum sum_;
  std::uint32_t reference_uv_;
};
} // namespace detail

// The type of `adc<26>`.
template <unsigned Pin>
struct adc_t : detail::adc_wiring {
  static_assert(Pin >= rp2350::adc_first_pin && Pin < pin_count,
                "a Pico 2 measures voltages at GPIO 26, 27 and 28 (29: a third of its supply)");
  static constexpr std::uint64_t pins = pin_bit<Pin>();

  // What start() gives for it: an adc::channel, for adc/volts.hpp's calls.
  template <class Chip>
  class part : public detail::adc_part<Chip, Pin - rp2350::adc_first_pin> {
  public:
    explicit part(const Chip& chip) noexcept : chip_(chip) {}
    // For the computer only (parts.hpp).
    template <class... Wires>
    void start(basic_computer<Chip, Wires...>& computer) {
      (void)detail::gpio_of(chip_).configure(Pin, rp2350::function::null,
                                             rp2350::adc_pad); // a pin that is there
      detail::adc_part<Chip, Pin - rp2350::adc_first_pin>::start(computer);
    }

  private:
    [[no_unique_address]] Chip chip_;
  };
};
template <unsigned Pin>
inline constexpr adc_t<Pin> adc{};

// The type of `temperature`: the sensor on the chip. It draws 40 microamperes from start() on.
struct temperature_t : detail::adc_wiring {
  // What start() gives for it.
  template <class Chip>
  class part : public detail::adc_part<Chip, rp2350::adc_temperature_input> {
  public:
    explicit part(const Chip&) noexcept {}
    // The chip's temperature in degrees Celsius, or an adc::error: canceled, no_buffer_space
    // when eight requests wait already, or what the converter said.
    auto read_celsius(io::cancel_token stop = {}) noexcept {
      return detail::celsius_awaiter<decltype(this->read_sum(1))>(*this, stop);
    }
  };
};
inline constexpr temperature_t temperature{};

} // namespace vtr::pico2
