// Brings an Ethernet port up: finds the PHY, lets it negotiate, waits for the link.
#include <cstdio>
#include <expected>
#include <vtr/phy/phy.hpp>
#include <vtr/phy/testing/sim_mdio.hpp>

namespace phy = vtr::phy;

// What the link came up as; not `up` if there was none after five seconds (no cable?).
// `wait_ms` stands still for so many milliseconds.
std::expected<phy::link_status, phy::error> bring_up(phy::mdio_bus auto& bus, auto&& wait_ms) {
  const auto address = phy::find_c22(bus);
  if (!address)
    return std::unexpected(address.error());
  phy::c22_phy port(bus, *address);
  if (const auto started = port.start_autoneg(); !started)
    return std::unexpected(started.error());

  for (int tries = 0; tries < 50; ++tries) {
    const auto link = port.status();
    if (!link || link->up)
      return link;
    wait_ms(100);
  }
  return phy::link_status{};
}

void show(const char* what, const std::expected<phy::link_status, phy::error>& link) {
  if (!link)
    std::printf("%s: %s\n", what,
                link.error() == phy::error::absent ? "no PHY on the bus" : "the PHY failed");
  else if (!link->up)
    std::printf("%s: no link\n", what);
  else
    std::printf("%s: %u Mb/s, %s duplex\n", what, link->mbps, link->full_duplex ? "full" : "half");
}

int main() {
  phy::testing::sim_mdio bus; // a simulated bus, with a gigabit PHY at address 3
  const auto wait_ms = [](int) {};
  show("nothing there", bring_up(bus, wait_ms));

  bus.add_c22(3);
  show("a gigabit switch", bring_up(bus, wait_ms));

  bus.c22p[3].lp.gig_fd = false;
  show("an old switch", bring_up(bus, wait_ms));

  bus.set_cable(3, false);
  show("no cable", bring_up(bus, wait_ms));
}
