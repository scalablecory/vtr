// The Raspberry Pi 3 code that the usage guides of bcm2835 and the bus libraries show, booted
// on QEMU's raspi3b: the example files themselves are linked into this image (CMakeLists.txt),
// and here they get what start-up code would give them.
// - hal/bcm2835's bcm2835_mast_pi.cpp asks QEMU's firmware for the board and its temperature.
//   Its watchdog is not started: QEMU resets the board at once.
// - libraries/platform/i2c's i2c_pi.cpp counts two starts in QEMU's at24c-eeprom at 0x50.
// - libraries/platform/spi's spi_pi.cpp asks QEMU's w25q80 on chip select 0 who it is.
// - libraries/platform/gpio's gpio_pi.cpp takes its pins, reads its output back and arms its
//   button, with the stop requested already: QEMU gives the pins of this board no far side.
// - libraries/platform/usb's usb_pi.cpp reads QEMU's usb-kbd, which the test types on.
#include "guides_board.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <vtr/gpio/gpio.hpp>
#include <vtr/i2c/i2c.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/spi/spi.hpp>

// What who_is_on_pi returns, mirrored from libraries/platform/spi/examples/spi_who.hpp: change
// both. The test sees a difference in the three numbers printed.
namespace who {
struct identity {
  unsigned maker = 0;
  unsigned kind = 0;
  unsigned size = 0;
};
} // namespace who

// The guides' functions.
bool tell_health_of_pi();
std::optional<int> heat_of_pi();
vtr::i2c::result<std::uint32_t> count_start_on_pi(std::uint32_t core_hz, bool on_qemu);
vtr::spi::result<who::identity> who_is_on_pi(std::uint32_t core_hz);
vtr::gpio::error lamp_on_pi(vtr::io::cancel_token stop);
bool typing_on_pi(vtr::exec::executor& time, vtr::aarch64::idle_source& idle,
                  interrupt_source& interrupts, void (*put)(char), vtr::io::cancel_token stop);

namespace {

// The last three characters typed. The test types "vtr" over and over, from before the keyboard
// is ready, so the first one that arrives can be any of them.
vtr::io::cancel_source seen_vtr;
std::array<char, 3> typed{};

void take(char c) {
  typed = {typed[1], typed[2], c};
  if (typed == std::array{'v', 't', 'r'})
    seen_vtr.request_cancel();
}

} // namespace

int vtr::platform::app_main() noexcept {
  // What the examples ask of a start-up: the peripherals mapped, and the core clock's rate.
  if (!map_mmio(phys_addr{0x3f00'0000}, 0x100'0000))
    return 1;
  std::uint32_t core_hz = 0;
  tree().each_compatible("brcm,bcm2835-i2c", [&](const devicetree::node& node) {
    core_hz = static_cast<std::uint32_t>(tree().clock_rate(node, 0).value_or(0));
    return false;
  });

  if (!tell_health_of_pi())
    return 1;
  print("bcm2835: the sensor says %d C\n", heat_of_pi().value_or(-1));

  for (int start = 0; start < 2; ++start) {
    const auto number = count_start_on_pi(core_hz, true);
    if (!number) {
      print("guides: i2c: error %u\n", static_cast<unsigned>(number.error()));
      return 1;
    }
    print("guides: i2c: start number %u\n", *number);
  }
  const auto found = who_is_on_pi(core_hz);
  if (!found) {
    print("guides: spi: error %u\n", static_cast<unsigned>(found.error()));
    return 1;
  }
  print("guides: spi: maker %02x, kind %02x, size %u\n", found->maker, found->kind, found->size);

  io::cancel_source stopped;
  stopped.request_cancel();
  const gpio::error lamp = lamp_on_pi(stopped.token());
  print("guides: gpio: %s (%u)\n", lamp == gpio::error::canceled ? "the lamp follows" : "failed",
        static_cast<unsigned>(lamp));
  if (lamp != gpio::error::canceled)
    return 1;

  guide_board on;
  if (!on.bind("brcm,bcm2708-usb", raspberry_pi::usb_interrupt, 0))
    return 1;
  print("guides: usb: type now\n");
  if (!typing_on_pi(on.time, on.idle, on.interrupts, take, seen_vtr.token()))
    return 1;
  print("guides: usb: vtr was typed\n");
  print("guides pi demo ok\n");
  return 0;
}
