// Pins of a Pico 2 that a program drives: `output<17>`, and `led`, the board's own lamp
// (decision 0276).
#pragma once

#include <cstdint>
#include <vtr/pico2/parts.hpp>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/rp2350.hpp>

namespace vtr::pico2 {

// The level that an output has from the start on.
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
} // namespace detail

// `output<17, high>`: a gpio::toggle_output. It has its level before the chip's clocks are
// started, and keeps it when the start fails and after a panic.
template <unsigned Pin, level At>
struct output_t : wiring {
  static constexpr std::uint64_t pins = pin_bit<Pin>();
  // What start() gives for it.
  template <class Chip>
  class part {
  public:
    explicit part(const Chip& chip) noexcept : chip_(chip) {}
    void write(bool level) noexcept { detail::gpio_of(chip_).write(Pin, level); }
    void toggle() noexcept { detail::gpio_of(chip_).toggle(Pin); }
    // The level at the pin, which a short circuit can make another than the one written.
    [[nodiscard]] bool read() noexcept { return detail::gpio_of(chip_).read(Pin); }

    // For the computer only (parts.hpp).
    void first() noexcept { (void)detail::gpio_of(chip_).output(Pin, At == level::high); }
    static void start(auto&) noexcept {}
    static bool poll() noexcept { return false; }
    static void stop() noexcept {}

  private:
    [[no_unique_address]] Chip chip_;
  };
};
template <unsigned Pin, level At = level::low>
inline constexpr output_t<Pin, At> output{};

// The board's own lamp, off at first. A Pico 2 W has it elsewhere, out of this pin's reach.
inline constexpr unsigned led_pin = 25;
inline constexpr output_t<led_pin, level::low> led{};

} // namespace vtr::pico2
