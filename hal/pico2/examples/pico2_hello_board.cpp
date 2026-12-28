// pico2_hello.hpp over the real chip. The main of platforms/rp2350-pico2/examples/hello.cpp calls
// it, and the build makes the file for the board of both. It has not run on one.
#include "pico2_hello.hpp"

#include <vtr/pico2/computer.hpp>

void hello_on_pico2();

static vtr::pico2::computer computer(hello::wires);

void hello_on_pico2() { hello::run(computer); }
