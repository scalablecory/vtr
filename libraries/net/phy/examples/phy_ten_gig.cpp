// Reads the link of a 10 gigabit PHY, whose registers are of the newer kind (clause 45).
#include <cstdio>
#include <vtr/phy/phy.hpp>
#include <vtr/phy/testing/sim_mdio.hpp>

namespace phy = vtr::phy;

int main() {
  phy::testing::sim_mdio bus;
  bus.add_c45(1);

  const auto show = [&](std::uint8_t address) {
    // guide: port
    phy::c45_phy port(bus, address);
    if (const auto link = port.status())
      std::printf("%s, %u Mb/s\n", link->up ? "up" : "down", link->mbps);
    else
      std::printf("%s\n", phy::describe(link.error()));
    // guide: end
  };
  show(1);
  bus.set_cable(1, false);
  show(1);
  show(2);
}
