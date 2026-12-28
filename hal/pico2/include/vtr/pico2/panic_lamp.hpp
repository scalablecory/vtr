// What a Pico 2 shows after a panic: its own lamp blinks for ever (decision 0276). For those who
// write a start-up; platforms/rp2350-pico2's panic calls it.
//
//   a start that failed    as many blinks as its error's number (3 to 8), then a pause
//   any other panic        on and on, without a pause
//
// It works before the clocks run, so a blink has no exact length: it is counted in turns of an
// empty loop. It takes about 0.3 s if a turn takes 3 cycles. On the ring oscillator that the
// chip starts with, that is with its usual 11 MHz; the datasheet allows 4.6 to 96.
//
// Every other pin that the program drove has the level of the list (rest.hpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vtr/pico2/pins.hpp>
#include <vtr/pico2/rest.hpp>
#include <vtr/pico2/start_error.hpp>
#include <vtr/rp2350/clocks.hpp>
#include <vtr/rp2350/rp2350.hpp>

namespace vtr::pico2 {

// One round of it, for the number of a start_error or 0. `write(bool)` sets the lamp, `rest()`
// lasts half a blink.
void blink_round(std::uint8_t blinks, auto&& write, auto&& rest) noexcept {
  for (unsigned n = blinks == 0 ? 1 : blinks; n != 0; --n) {
    write(true);
    rest();
    write(false);
    rest();
  }
  for (unsigned n = blinks == 0 ? 0 : 8; n != 0; --n)
    rest();
}

// Never returns. It takes the pins out of their reset, where they still are after a panic that
// came before the start. `meanwhile()`, if there is one, is called again and again, some thousand
// times in each half of a blink; it makes the blinks longer by its own time.
template <class Chip, class Meanwhile = std::nullptr_t>
[[noreturn]] void show_panic(const Chip& chip, Meanwhile meanwhile = {}) noexcept {
  using namespace rp2350;
  using registers = typename Chip::registers;
  resets<registers> held(chip.at(base::resets));
  // Without its pins the board shows nothing: start_error::pins is for a debugger alone.
  while (!held.release(reset_bit(block_reset::io_bank0) | reset_bit(block_reset::pads_bank0))) {
  }
  rest_pins(chip);
  auto pins = detail::gpio_of(chip);
  (void)pins.output(led_pin, false);
  // Which source the processor's clock has: 2 is a PLL, once the clocks have settled.
  const bool settled =
      chip.at(base::clocks).template read<std::uint32_t>(clocks_regs::sys_selected::offset) == 2;
  const std::uint32_t turns = settled ? 7'500'000 : 550'000;
  for (;;)
    blink_round(
        detail::blinks, [&](bool on) { pins.write(led_pin, on); },
        [&] {
          for (std::uint32_t n = turns; n != 0; --n) {
            asm volatile("");
            if constexpr (!std::is_same_v<Meanwhile, std::nullptr_t>)
              if (n % 1024 == 0)
                meanwhile();
          }
        });
  (void)meanwhile;
}

} // namespace vtr::pico2
