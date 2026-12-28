// What the start-up and the runtime do with the board itself. In a file of its own: the tests that
// boot them on another board (tests/an505.hpp) have these functions themselves, and the linker
// then takes nothing from here.
#include <vtr/pico2/computer.hpp>
#include <vtr/pico2/rest.hpp>
#include <vtr/rp2350/earlier_program.hpp>
#include <vtr/rp2350/rp2350.hpp>

extern "C" {
void vtr_pico2_begin() noexcept;
void vtr_pico2_pins_rest() noexcept;
// The same, unless serving.cpp has one that does more.
[[gnu::weak, gnu::alias("vtr_pico2_pins_rest")]] void vtr_pico2_rest() noexcept;
// link.ld: the levels of each list whose computer the program starts, constants in the flash.
extern const vtr::rp2350::pin_levels __pico2_lists_start[], __pico2_lists_end[];
}

// Reset calls it before the variables have their first values: it reads and writes none.
void vtr_pico2_begin() noexcept {
  using vtr::pico2::mapped_chip;
  namespace base = vtr::rp2350::base;
  // With two lists nobody knows yet which of them holds.
  const bool one = __pico2_lists_end - __pico2_lists_start == 1;
  vtr::rp2350::end_earlier_program<mapped_chip::registers>(
      {.resets = mapped_chip::at(base::resets),
       .psm = mapped_chip::at(base::psm),
       .watchdog = mapped_chip::at(base::watchdog),
       .powman = mapped_chip::at(base::powman),
       .clocks = mapped_chip::at(base::clocks),
       .pins = {mapped_chip::at(base::io_bank0), mapped_chip::at(base::pads_bank0),
                mapped_chip::at(base::sio)}},
      one ? __pico2_lists_start[0] : vtr::rp2350::pin_levels{});
}

// The program is over: each pin that it drove has the level of its list.
void vtr_pico2_pins_rest() noexcept { vtr::pico2::rest_pins(vtr::pico2::mapped_chip{}); }
