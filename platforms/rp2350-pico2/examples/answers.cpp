// The program of hal/pico2's guide that does what is typed, for a Raspberry Pi Pico 2.
#include <vtr/platform/platform.hpp>

void answers_on_pico2(); // hal/pico2/examples/pico2_answers_board.cpp

int vtr::platform::app_main() noexcept {
  answers_on_pico2();
  return 0;
}
