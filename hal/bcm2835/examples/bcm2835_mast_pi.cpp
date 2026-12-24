// The board's side of bcm2835_mast.hpp: a Raspberry Pi 3 without an operating system. A
// start-up of your own calls it, with the memory from 0x3f00'0000 on mapped as device memory.
#include "bcm2835_mast.hpp"

#include <vtr/aarch64/aarch64.hpp>
#include <vtr/bcm2835/system_timer.hpp>

// guide: ask
namespace pi = vtr::bcm2835;
using registers = vtr::regs::mmio_bus<>;
using clock_1mhz = pi::system_clock<registers>;

// How the board is, or nothing if its firmware does not answer within a second.
std::optional<mast::health> health_of_pi() {
  // The firmware runs on another processor, which does not see this one's caches.
  alignas(64) static std::uint32_t words[32];
  static pi::firmware<registers, vtr::aarch64::noncoherent_memory, clock_1mhz> firmware(
      registers(0x3f00'b880), words, 0xc000'0000, // where that processor finds address 0
      clock_1mhz{registers(0x3f00'3000)});
  return mast::ask(firmware);
}
// guide: end

// guide: guard
// Calls `work` again and again, until it returns false.
void work_on_pi(bool (*work)()) {
  pi::pm<registers> power(registers(0x3f10'0000));
  mast::work_guarded(power, work);
}
// guide: end
