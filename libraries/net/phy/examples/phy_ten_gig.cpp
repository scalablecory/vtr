// Reads the link of a 10 gigabit PHY, whose registers are of the newer kind (clause 45).
#include <cstdio>
#include <vtr/phy/phy.hpp>
#include <vtr/phy/testing/sim_mdio.hpp>

namespace phy = vtr::phy;

int main() {
  phy::testing::sim_mdio bus;
  bus.add_c45(1);

  // guide: port
  phy::c45_phy port(bus, 1);
  // First: it finds out which parts this PHY has.
  if (const auto id = port.identify(); !id) {
    std::puts(id.error() == phy::error::absent ? "no such PHY at address 1" : "the bus failed");
    return 1;
  }
  const auto show = [&] {
    if (const auto link = port.status())
      std::printf("%s, %u Mb/s\n", link->up ? "up" : "down", link->mbps);
    else
      std::puts("the bus failed");
  };
  show();
  // guide: end

  bus.set_cable(1, false);
  show();
}
