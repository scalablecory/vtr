// pwm_pico2.hpp over the real chip. The main of platforms/rp2350-pico2/examples/cooler.cpp calls
// it, and the build makes the file for the board of both. It has not run on one.
#include "pwm_pico2.hpp"

#include <vtr/pico2/computer.hpp>

void cooler_on_pico2();

static vtr::pico2::computer computer(cooler::wires);

void cooler_on_pico2() { cooler::run(computer); }
