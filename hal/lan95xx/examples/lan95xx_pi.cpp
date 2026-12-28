// The program for a Raspberry Pi 3B, on a simulated one: its network chip on its hub, and a PC that
// sleeps at the other end of the cable.
#include "pi_bench.hpp"
#include "wake_pi.hpp"

#include <cstdio>
#include <vtr/core/failure.hpp>

using sim_pi = vtr::raspberry_pi::testing::sim_pi<vtr::sim::world>;

namespace {

// The PC looks at its cable a hundred times a second, as long as the program runs.
void stay_plugged_in(vtr::sim::world& world, sleeping_pc& pc) {
  (void)pc.poll();
  world.after(vtr::time::milliseconds(10), [&world, &pc] { stay_plugged_in(world, pc); });
}

} // namespace

int main() {
  static vtr::sim::world world; // simulated time
  static sim_pi chip(world);
  static vtr::usb::testing::hub_model hub{5};
  static vtr::lan95xx::testing::lan95xx_model network_chip{
      {.eeprom_mac = vtr::io::mac_address::broadcast(), .bulk_packet = 512}};
  static sleeping_pc pc{.world = world, .chip = network_chip};
  network_chip.speed = hub.speed = vtr::usb::speed::high;
  hub.plug(1, &network_chip);
  chip.usb.attach(&hub);
  stay_plugged_in(world, pc);

  static sim_pi::computer_type computer(chip);
  try {
    std::puts(wake_from_pi(computer, pc.address) ? "it is awake" : "it does not wake up");
  } catch (const vtr::failure& e) {
    std::printf("the Pi: %s\n", e.what());
    return 1;
  }
}
