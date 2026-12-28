// ti_lamp_pico2.hpp over the real chip. The main of platforms/rp2350-pico2/examples/heat_lamp.cpp
// calls it, and the build makes the file for the board of both. It has not run on one.
#include "ti_lamp_pico2.hpp"

#include <vtr/pico2/computer.hpp>
#include <vtr/ti/tmp117_thermometer.hpp>

void lamp_on_pico2();

static vtr::pico2::computer computer(heat_lamp::wires);

void lamp_on_pico2() { heat_lamp::run(computer); }
