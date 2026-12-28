// What the start-up and the runtime do with the board itself. In a file of its own: the tests that
// boot them on another board (tests/an505.hpp) have these functions themselves, and the linker
// then takes nothing from here.
#include <vtr/pico2/computer.hpp>
#include <vtr/pico2/rest.hpp>

extern "C" {
void vtr_pico2_rest() noexcept;
}

// The program is over: each pin that it drove has the level of its list.
void vtr_pico2_rest() noexcept { vtr::pico2::rest_pins(vtr::pico2::mapped_chip{}); }
