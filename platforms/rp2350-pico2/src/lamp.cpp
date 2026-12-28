// The lamp that shows a panic, for serving.cpp, which calls its part between the blinks. In a file
// of its own: the start-up's tests have another board (tests/an505.hpp), and a lamp of their own.
#include <vtr/pico2/computer.hpp>
#include <vtr/pico2/panic_lamp.hpp>

extern "C" [[noreturn]] void vtr_pico2_lamp(void (*meanwhile)() noexcept) noexcept {
  vtr::pico2::show_panic(vtr::pico2::mapped_chip{}, meanwhile);
}
