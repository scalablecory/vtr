// Brings an Ethernet port up: finds the PHY, lets it negotiate, waits for the link.
#include <cstdio>
#include <vtr/phy/link_follower.hpp>
#include <vtr/phy/testing/sim_mdio.hpp>

namespace phy = vtr::phy;

// `clock` has the time, and sleeps.
void bring_up(phy::mdio_bus auto& bus, auto& clock) {
  const auto address = phy::find_c22(bus);
  if (!address)
    return std::printf("no port: %s\n", phy::describe(address.error())), void();

  phy::link_follower port(phy::c22_phy(bus, *address));
  if (const auto link = port.wait_for_link(clock, vtr::time::seconds(5)))
    std::printf("%u Mb/s, %s duplex\n", link->mbps, link->full_duplex ? "full" : "half");
  else if (const auto why = port.trouble())
    std::printf("no link: %s\n", phy::describe(*why));
  else
    std::puts("no link after five seconds: is there a cable?");
}

// The bench: a clock that jumps, and a simulated bus.
struct jumping_clock {
  vtr::time::instant time{};
  vtr::time::instant now() const noexcept { return time; }
  void sleep_until(vtr::time::instant wake) { time = wake; }
};

int main() {
  phy::testing::sim_mdio bus;
  jumping_clock clock;
  bring_up(bus, clock); // nothing there

  bus.add_c22(3); // a gigabit PHY, and a gigabit switch at the other end
  bring_up(bus, clock);

  bus.c22p[3].lp.gig_fd = false; // an old switch
  bring_up(bus, clock);

  bus.set_cable(3, false);
  bring_up(bus, clock);
}
