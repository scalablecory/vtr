// The lamp that warns of heat, of hal/ti's guide, as a program for a Raspberry Pi Pico 2.
#include <vtr/platform/platform.hpp>

void lamp_on_pico2(); // hal/ti/examples/ti_lamp_pico2.cpp

int vtr::platform::app_main() noexcept {
  lamp_on_pico2();
  return 0;
}
