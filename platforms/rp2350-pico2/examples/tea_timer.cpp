// The timer for tea, of libraries/platform/i2s's guide, as a program for a Raspberry Pi Pico 2.
#include <vtr/platform/platform.hpp>

void tea_timer_on_pico2(); // libraries/platform/i2s/examples/i2s_tea_pico2.cpp

int vtr::platform::app_main() noexcept {
  tea_timer_on_pico2();
  return 0;
}
