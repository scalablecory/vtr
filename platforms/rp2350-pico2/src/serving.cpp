// The end of a program whose list has a part that goes on after it, as `usb_text` does: a computer
// may come later and ask what was said. In a file of its own: the linker takes it for the
// variables here, which only such a part names (vtr/pico2/computer.hpp), and then these functions
// stand in the place of the weak ones in runtime.cpp and board.cpp. Any other image has none of it.
//
// The board stays awake then: a computer that meets it waits 50 ms for an answer.
//
// The part may be what is broken. When it panics or faults while it says a program's last words,
// it is asked no more, and the lamp alone shows the end. One case is beyond help: a program that
// faults, and whose part faults while it says so. A processor does not take a fault within a
// fault: it stands still, the lamp dark, until a watchdog ends that.
#include <cstdint>
#include <vtr/pico2/computer.hpp>
#include <vtr/pico2/last_words.hpp>
#include <vtr/pico2/text_sink.hpp>
#include <vtr/platform/detail/panic_text.hpp>
#include <vtr/platform/platform.hpp>

extern "C" {
// link.ld: no start-up clears it. last_words.hpp tells whether it holds something.
[[gnu::section(".noinit")]] vtr::pico2::last_words vtr_pico2_last_words;
constinit const vtr::pico2::after_end* vtr_pico2_after_end = nullptr;
extern const char __build_id_start[], __build_id_end[]; // link.ld

[[noreturn]] void vtr_panic_handler(const char* message, const char* file, unsigned line) noexcept;
void vtr_pico2_rest() noexcept;
void vtr_pico2_pins_rest() noexcept; // board.cpp
// lamp.cpp
[[noreturn]] void vtr_pico2_lamp(void (*meanwhile)() noexcept) noexcept;
}

// The first bytes of the linker's build id, a hash of the image, behind the 16 of its note's head.
std::uint32_t vtr_pico2_build() noexcept {
  return __build_id_end - __build_id_start < 20
             ? 0
             : *reinterpret_cast<const std::uint32_t*>(__build_id_start + 16);
}

namespace {

constinit bool ended = false;    // the program has: what comes now is of the part itself
constinit bool panicked = false; // and has said why

// The part that goes on, or null. A fault may come before the variables have their first values:
// the report of it makes `console` null, and nothing else.
const vtr::pico2::after_end* part() noexcept {
  return vtr::pico2::console != nullptr ? vtr_pico2_after_end : nullptr;
}
void serve() noexcept {
  if (part() != nullptr)
    part()->serve();
}
void come_to_rest() noexcept {
  ended = true;
  vtr_pico2_pins_rest();
  if (part() != nullptr)
    part()->over();
}
[[nodiscard]] bool in_a_fault() noexcept {
  std::uint32_t number;
  asm volatile("mrs %0, ipsr" : "=r"(number));
  return number != 0;
}

} // namespace

// What ends a program calls it before its first word (startup.cpp, runtime.cpp, and throw-trace
// through vtr_program_ends).
void vtr_pico2_rest() noexcept {
  if (ended && in_a_fault())
    vtr::pico2::console = nullptr;
  come_to_rest();
}

void vtr_panic_handler(const char* message, const char* file, unsigned line) noexcept {
  vtr::pico2::mapped_chip::mask_interrupts();
  if (panicked)
    vtr::pico2::console = nullptr;
  panicked = true;
  come_to_rest();
  vtr::platform::detail::say_panic(message, file, line);
  vtr_pico2_lamp(serve);
}

[[noreturn]] void vtr::platform::finish(int status) noexcept {
  if (status != 0)
    vtr_panic_handler("the program ended with a failure", "", 0);
  come_to_rest();
  for (;;)
    serve();
}
