// pico2_answers.hpp over the real chip. The main of platforms/rp2350-pico2/examples/answers.cpp
// calls it, and the build makes the file for the board of both. It has not run on one.
#include "pico2_answers.hpp"

#include <vtr/pico2/computer.hpp>

void answers_on_pico2();

static vtr::pico2::computer computer(answers::wires);

void answers_on_pico2() { answers::run(computer); }
