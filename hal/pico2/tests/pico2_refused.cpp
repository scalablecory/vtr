// Compile-fail tests (pico2_refused_*): case 0, a program that is right, must compile, and each
// other case must fail with the words that CMakeLists.txt names for it.
#include <vtr/pico2/computer.hpp>

namespace pico = vtr::pico2;

int main() {
#if VTR_CASE == 1 // SCK and MOSI swapped
  pico::computer computer(pico::spi<19, 18, 16, 17>);
#elif VTR_CASE == 2 // MOSI and MISO swapped
  pico::computer computer(pico::spi<18, 16, 19, 17>);
#elif VTR_CASE == 3 // the other block's MOSI
  pico::computer computer(pico::spi<18, 11, 16, 17>);
#elif VTR_CASE == 4 // no chip select
  pico::computer computer(pico::spi<18, 19, 16>);
#elif VTR_CASE == 5 // a chip select that is MOSI too
  pico::computer computer(pico::spi<18, 19, 16, 19>);
#else
  pico::computer computer(pico::spi<18, 19, 16, 17>);
#endif
  auto [bus] = computer.start();
#if VTR_CASE == 6 // a pin that is no chip select of the list
  auto chip = bus.chip(20, 1'000'000);
#elif VTR_CASE == 7  // the pin and the clock swapped
  auto chip = bus.chip(1'000'000, 17);
#elif VTR_CASE == 8  // the select's number for its pin
  auto chip = bus.chip(0, 1'000'000);
#elif VTR_CASE == 9  // no clock
  auto chip = bus.chip(17);
#elif VTR_CASE == 10 // the chip dropped
  bus.chip(17, 1'000'000);
#elif VTR_CASE == 11 // a pin that is only known when the program runs
  unsigned pin = 17;
  auto chip = bus.chip(pin, 1'000'000);
#elif VTR_CASE == 12 // a number that is no text
  pico::say("The chip has ", 21.5, " degrees.");
#else
  [[maybe_unused]] auto chip = bus.chip(17, 1'000'000);
#endif
}
