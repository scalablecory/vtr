// The level that a pin of a Pico 2 has when nobody decides (decision 0276). The list says it:
// `output<17, high>`. **The pin has it from the program's start-up on, before any constructor,
// until the program writes, and again from a panic, a fault, an exception out of `run`, and the
// end of the program.**
//
// So the list is where a program says what is safe: a heater is off, a warning lamp is lit, a fan
// turns.
//
// What is not covered:
//   - After power-on, until the start-up runs, no pin is driven. A resistor on the board decides
//     then, and a heater or a motor needs one.
//   - A program that hangs still counts as deciding, until the `watchdog` of the list restarts the
//     board. One that hangs in a constructor, or anywhere before its first `dog.start()`, has its
//     pins at these levels already, and nothing restarts it.
//   - From the watchdog's reset until the start-up runs a pin goes on driving the level that it
//     had at that instant. One that PWM switches may stand at either, however short its pulses.
//   - A program with computers of two different lists has no single list to begin with: its pins
//     are pulled down until start().
#pragma once

#include <cstdint>
#include <vtr/rp2350/earlier_program.hpp>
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

// The levels of a list whose computer is started somewhere in the program. The start-up finds
// them by this name: platforms/rp2350-pico2/link.ld gathers these constants. Change both.
template <std::uint32_t Pins, std::uint32_t High>
inline constexpr rp2350::pin_levels listed_levels{Pins, High};

// Those of the computer that runs: set by its start(), null after its end. A panic reads it.
inline constinit const rp2350::pin_levels* resting = nullptr;

// Every pin that a list drives has its level of the list, whatever drove it before.
template <class Chip>
void to_rest(const Chip& chip, const rp2350::pin_levels& levels) noexcept {
  auto pins = gpio_of(chip);
  rp2350::drive(pins, levels);
}
} // namespace detail

// For those who write a start-up: the program is over, and every pin that it drove has the level
// of the list again. Call it before anything that takes time, such as the text of a panic. It
// touches nothing while no computer runs.
template <class Chip>
void rest_pins(const Chip& chip) noexcept {
  if (detail::resting != nullptr)
    detail::to_rest(chip, *detail::resting);
}

} // namespace vtr::pico2
