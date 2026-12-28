// The end of a program whose list has a part that goes on after it, as `usb_text` does: a computer
// may come later and ask what was said. In a file of its own: the linker takes it for the two
// variables here, which only such a part names (vtr/pico2/computer.hpp), and then these functions
// stand in the place of the weak ones in runtime.cpp and board.cpp. Any other image has none of it.
//
// The board stays awake then: a computer that meets it waits 50 ms for an answer.
#include <vtr/pico2/computer.hpp>
#include <vtr/pico2/last_words.hpp>
#include <vtr/pico2/panic_lamp.hpp>
#include <vtr/pico2/text_sink.hpp>
#include <vtr/platform/detail/panic_text.hpp>
#include <vtr/platform/platform.hpp>

extern "C" {
// link.ld: no start-up clears it. last_words.hpp tells whether it holds something.
[[gnu::section(".noinit")]] vtr::pico2::last_words vtr_pico2_last_words;
constinit const vtr::pico2::after_end* vtr_pico2_after_end = nullptr;

[[noreturn]] void vtr_panic_handler(const char* message, const char* file, unsigned line) noexcept;
void vtr_pico2_rest() noexcept;
void vtr_pico2_pins_rest() noexcept; // board.cpp
}

namespace {

// The program has ended. A panic after that is one of the part itself, and the lamp alone shows it.
constinit bool ended = false;

// The part that goes on, or null. A fault may come before the variables have their first values:
// the report of it makes `console` null, and nothing else.
const vtr::pico2::after_end* part() noexcept {
  return vtr::pico2::console != nullptr ? vtr_pico2_after_end : nullptr;
}
void serve() noexcept {
  if (part() != nullptr)
    part()->serve();
}

} // namespace

// Each end of a program calls it before its first word (startup.cpp and runtime.cpp).
void vtr_pico2_rest() noexcept {
  vtr_pico2_pins_rest();
  if (part() != nullptr)
    part()->over();
}

void vtr_panic_handler(const char* message, const char* file, unsigned line) noexcept {
  vtr::pico2::mapped_chip::mask_interrupts();
  if (ended)
    vtr::pico2::console = nullptr;
  ended = true;
  vtr_pico2_rest();
  vtr::platform::detail::say_panic(message, file, line);
  vtr::pico2::show_panic(vtr::pico2::mapped_chip{}, serve);
}

[[noreturn]] void vtr::platform::finish(int status) noexcept {
  if (status != 0)
    vtr_panic_handler("the program ended with a failure", "", 0);
  ended = true;
  vtr_pico2_rest();
  for (;;)
    serve();
}
