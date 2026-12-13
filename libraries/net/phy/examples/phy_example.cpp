// phy: find the PHY on an MDIO bus, identify it, negotiate and read the link the MAC must
// be set to. The bus here is the tests' simulated one (a Marvell-like PHY at address 23,
// as QEMU's Cadence GEM has); on a board it is the MAC's management interface (the GEM's
// PHY maintenance register, `cadence::gem_mdio`) or any type with read and write.
#include "sim_phy.hpp"

#include <cstdio>

using namespace vtr;

int main() {
  phy::testing::sim_mdio bus;
  bus.add_c22(23);
  const auto addr = phy::find_c22(bus);
  if (!addr) {
    std::printf("no PHY on the bus\n");
    return 1;
  }
  phy::c22_phy p(bus, *addr);
  const auto id = p.identify();
  if (!id || !p.reset() || !p.start_autoneg()) {
    std::printf("PHY at %u did not answer\n", *addr);
    return 1;
  }
  std::printf("PHY at %u: id 0x%08x (OUI 0x%06x, model %u, revision %u)\n", *addr, id->raw, id->oui,
              id->model, id->revision);
  // A composition polls this every second or so (no PHY interrupt is wired).
  const auto c = p.link_changed();
  if (!c || !*c || !(*c)->up) {
    std::printf("link down\n");
    return 1;
  }
  std::printf("link up: %u Mb/s %s duplex%s\n", (*c)->mbps, (*c)->full_duplex ? "full" : "half",
              (*c)->autoneg ? ", negotiated" : "");
  bus.set_cable(*addr, false);
  const auto d = p.link_changed();
  std::printf("cable out: link %s\n", d && *d && !(*d)->up ? "down" : "?");
  return d && *d && !(*d)->up ? 0 : 1;
}
