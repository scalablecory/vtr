// The GEM twin's own scenario (board_gem.hpp): what its link path (gem_link.hpp) makes of a
// PHY that loses its power.
#include "twin.hpp"

using namespace m1_sim;

TEST_CASE("m1-sim gem: a PHY without power is a link down, and it is started when it is back") {
  world_cfg c;
  c.seed = 37;
  c.clients = {seconds(30), minutes(2), instant{seconds(60).ns}}; // each again within 3 min
  c.resolve_every = seconds(30);
  sim_world w(c);
  w.start();
  w.run_for(minutes(2));
  REQUIRE(w.app->dhcp->current() == dhcp::state::bound);
  const unsigned events = w.app->link_changes();
  const auto reboots = w.app->dhcp->stats().reboots;
  const auto reprobes = w.app->service->responder.stats().reprobes;
  phy::testing::sim_mdio& bus = w.app->dev.mdio_bus();
  auto& chip = bus.c22p[device_model::phy_address];

  chip.present = false;
  w.run_for(seconds(20));
  CHECK_EQ(w.app->link_changes(), events + 1);
  CHECK_EQ(w.app->watch->interval(), 1u); // a PHY that is gone answers at once: asked each second

  const unsigned starts = chip.an_restarts;
  bus.add_c22(device_model::phy_address); // its registers at their defaults
  w.run_for(seconds(10));
  CHECK_EQ(chip.an_restarts, starts + 1);
  CHECK_EQ(w.app->link_changes(), events + 2);
  // The link's return reached DHCP (the lease confirmed) and mDNS (probed again).
  CHECK_EQ(w.app->dhcp->stats().reboots, reboots + 1);
  CHECK(w.app->service->responder.stats().reprobes > reprobes);
  std::fill(w.sh.client_succeeded.begin(), w.sh.client_succeeded.end(), false);
  w.run_for(minutes(3));
  CHECK_EQ(w.clients_served(), w.clients_total());
  CHECK_EQ(w.spins, 0u);
}
