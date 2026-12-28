// The lamp of a Raspberry Pi Pico 2 blinks.
#include "blink.hpp"

#include <vtr/pico2/computer.hpp>
#include <vtr/platform/platform.hpp>

static blink::pico::computer computer(blink::wires);

int vtr::platform::app_main() noexcept {
  auto [lamp] = computer.start();
  computer.run(blink::program(computer.time(), lamp));
  return 0;
}
