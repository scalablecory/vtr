// What the start-up and the runtime do with the board itself. In a file of its own: the tests that
// boot them on another board (tests/an505.hpp) have these functions themselves, and the linker
// then takes nothing from here.
#include <vtr/pico2/computer.hpp>
#include <vtr/pico2/rest.hpp>
#include <vtr/rp2350/earlier_program.hpp>
#include <vtr/rp2350/rp2350.hpp>

extern "C" {
void vtr_pico2_begin() noexcept;
void vtr_pico2_rest() noexcept;
}

// Reset calls it before the variables have their first values: it reads and writes none.
void vtr_pico2_begin() noexcept {
  using vtr::pico2::mapped_chip;
  namespace base = vtr::rp2350::base;
  vtr::rp2350::end_earlier_program(mapped_chip::at(base::resets), mapped_chip::at(base::psm),
                                   mapped_chip::at(base::watchdog), mapped_chip::at(base::sio),
                                   mapped_chip::at(base::pads_bank0));
}

// The program is over: each pin that it drove has the level of its list.
void vtr_pico2_rest() noexcept { vtr::pico2::rest_pins(vtr::pico2::mapped_chip{}); }
