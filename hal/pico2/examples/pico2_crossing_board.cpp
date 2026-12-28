// The lights of pico2_crossing.hpp on a Raspberry Pi Pico 2. A start-up calls it (rp2350-pico2
// has one). Compiled for the chip by the build; it has not run on one.
#include "pico2_crossing.hpp"

#include <climits>
#include <vtr/pico2/computer.hpp>

void show_crossing();

static vtr::pico2::computer computer(crossing::wires);

void show_crossing() {
  (void)computer.start();
  computer.run(crossing::run(computer, INT_MAX));
}
