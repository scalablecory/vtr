// The fan that cools a box, of libraries/platform/pwm's guide, as a program for a Raspberry Pi
// Pico 2.
#include <vtr/platform/platform.hpp>

void cooler_on_pico2(); // libraries/platform/pwm/examples/pwm_pico2.cpp

int vtr::platform::app_main() noexcept {
  cooler_on_pico2();
  return 0;
}
