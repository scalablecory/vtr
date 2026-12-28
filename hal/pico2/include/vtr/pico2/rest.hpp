// The level that a pin of a Pico 2 has when nobody decides (decision 0276). The list says it:
// `output<17, high>`. **The pin has it from the start until the program writes, and again from a
// panic, a fault, an exception out of `run`, and the end of the program.**
//
// So the list is where a program says what is safe: a heater is off, a warning lamp is lit, a fan
// turns.
//
// Three cases are not covered. Between power-on and start() no pin is driven: a resistor on the
// board decides then, and a heater or a motor needs one. After the watchdog's restart a pin goes
// on driving its last level until the start-up runs. And a program that hangs still counts as
// deciding, until the `watchdog` of the list restarts the board.
#pragma once

#include <bit>
#include <cstdint>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/rp2350.hpp>

namespace vtr::pico2 {

// The level that a pin has when nobody decides.
enum class level : bool { low, high };
inline constexpr level low = level::low, high = level::high;

namespace detail {
// The pins' registers, made at each use: for a mapped chip they are constants.
template <class Chip>
auto gpio_of(const Chip& chip) noexcept {
  return rp2350::gpio<typename Chip::registers>({chip.at(rp2350::base::io_bank0),
                                                 chip.at(rp2350::base::pads_bank0),
                                                 chip.at(rp2350::base::sio)});
}

// Pins that a list drives, and those of them that rest high: a bit per GPIO.
struct rest_levels {
  std::uint32_t pins = 0, high = 0;
};
// Those of the computer that runs: set by its start(), cleared by its end. A panic reads it.
inline constinit rest_levels resting{};

// Makes each of them an output of the program's at its level, whatever drove the pin before. A
// pin that has the level already does not move.
template <class Chip>
void to_rest(const Chip& chip, rest_levels levels) noexcept {
  auto pins = gpio_of(chip);
  for (std::uint32_t left = levels.pins; left != 0; left &= left - 1) {
    const auto pin = static_cast<unsigned>(std::countr_zero(left));
    (void)pins.output(pin, ((levels.high >> pin) & 1u) != 0); // a pin that is there
  }
}
} // namespace detail

// For those who write a start-up: the program is over, and every pin that it drove has the level
// of the list again. Call it before anything that takes time, such as the text of a panic. It
// touches nothing while no computer runs.
template <class Chip>
void rest_pins(const Chip& chip) noexcept {
  detail::to_rest(chip, detail::resting);
}

} // namespace vtr::pico2
