// The board's side of bcm2835_mast.hpp: a Raspberry Pi 3 without an operating system. A
// start-up of your own calls it, with the memory from 0x3f00'0000 on mapped as device memory.
#include "bcm2835_mast.hpp"

#include <expected>
#include <optional>
#include <vtr/aarch64/aarch64.hpp>
#include <vtr/bcm2835/system_timer.hpp>
#include <vtr/bcm2835/thermal.hpp>

// guide: ask
namespace pi = vtr::bcm2835;
using registers = vtr::regs::mmio_bus<>;
using clock_1mhz = pi::system_clock<registers>;

std::expected<mast::health, pi::firmware_error> health_of_pi() {
  // The firmware runs on another processor, which does not see this one's caches.
  alignas(64) static std::uint32_t words[32];
  static pi::firmware<registers, vtr::aarch64::noncoherent_memory, clock_1mhz> firmware(
      registers(0x3f00'b880), words, 0xc000'0000, // where that processor finds address 0
      clock_1mhz{registers(0x3f00'3000)});
  return mast::ask(firmware);
}

// Says it on the serial port. False if the firmware could not be asked.
bool tell_health_of_pi() {
  const auto health = health_of_pi();
  if (!health) {
    vtr::aarch64::print("bcm2835: %s\n", mast::reason(health.error()));
    return false;
  }
  char board[40] = {}; // print takes no string_view
  health->board.copy(board, sizeof board - 1);
  vtr::aarch64::print("bcm2835: %s, %u MB, %d C%s\n", board, health->memory_mb, health->celsius,
                      health->weak_supply ? ", weak power supply" : "");
  return true;
}
// guide: end

// guide: sensor
// The temperature from the chip's own sensor, in degrees, without asking the firmware.
std::optional<int> heat_of_pi() {
  pi::thermal<registers> sensor(registers(0x3f21'2000), pi::thermal_bcm2837);
  sensor.init(); // starts it, unless the firmware did
  const auto heat = sensor.read();
  if (!heat)
    return std::nullopt;
  return *heat / 1000;
}
// guide: end

// guide: guard
// Calls `work` again and again, until it returns false.
void work_on_pi(bool (*work)()) {
  pi::pm<registers> power(registers(0x3f10'0000));
  mast::work_guarded(power, work);
}
// guide: end
