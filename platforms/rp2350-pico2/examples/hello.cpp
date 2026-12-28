// The first program of hal/pico2's guide, for a Raspberry Pi Pico 2.
#include <vtr/platform/platform.hpp>

void hello_on_pico2(); // hal/pico2/examples/pico2_hello_board.cpp

int vtr::platform::app_main() noexcept {
  hello_on_pico2();
  return 0;
}
