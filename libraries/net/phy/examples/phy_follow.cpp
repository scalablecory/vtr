// Follows a link for as long as a device runs: cables pulled, a bus that hangs, a PHY gone.
#include <algorithm>
#include <cstdio>
#include <vtr/phy/link_follower.hpp>
#include <vtr/phy/testing/sim_mdio.hpp>

namespace phy = vtr::phy;
using vtr::time::instant;

// The bench: a clock that jumps to where the program sleeps to, and what happens meanwhile.
struct story {
  phy::testing::sim_mdio& bus;
  instant time{};
  int chapter = 0;

  instant now() const noexcept { return time; }
  long long seconds() const { return time.since_epoch().count_ms() / 1000; }
  bool sleep_until(instant wake) {
    time = std::max(time, wake);
    if (begins(1, 3, "the cable is pulled"))
      bus.set_cable(3, false);
    if (begins(2, 6, "and put in again"))
      bus.set_cable(3, true);
    if (begins(3, 9, "it is out for a moment, between two looks")) {
      bus.set_cable(3, false);
      bus.set_cable(3, true);
    }
    if (begins(4, 12, "the bus hangs"))
      bus.fail_from = 0;
    if (begins(5, 120, "it works again"))
      bus.fail_from = -1;
    if (begins(6, 200, "the PHY loses its power"))
      bus.c22p[3].present = false;
    if (begins(7, 210, "and has it again"))
      bus.add_c22(3); // as new: all its registers at their defaults
    return seconds() < 400;
  }
  bool begins(int next, long long at, const char* what) {
    if (chapter != next - 1 || seconds() < at)
      return false;
    std::printf("%s\n", what);
    chapter = next;
    return true;
  }
};

int main() {
  phy::testing::sim_mdio bus;
  bus.add_c22(3);
  story clock{bus};

  // guide: follow
  phy::link_follower port(phy::c22_phy(bus, 3));
  do {
    if (const auto link = port.poll(clock.now())) // it changed: tell the network device
      std::printf("%4lld s  %s, %u Mb/s\n", clock.seconds(), link->up ? "up" : "down", link->mbps);
  } while (clock.sleep_until(port.next_deadline()));
  // guide: end
}
