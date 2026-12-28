// i2s_tea_pico2.hpp over the real chip. The main of platforms/rp2350-pico2/examples/tea_timer.cpp
// calls it, and the build makes the file for the board of both. It has not run on one.
#include "i2s_tea_pico2.hpp"

#include <vtr/pico2/computer.hpp>

void tea_timer_on_pico2();

static vtr::pico2::computer computer(tea::wires);

void tea_timer_on_pico2() { tea::run(computer); }
