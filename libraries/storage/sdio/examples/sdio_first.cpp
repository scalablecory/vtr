// Shows what SDIO card is on the lines, and then what an empty socket says. The card is a
// simulated one.
#include "io_card_facts.hpp"

#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sdio/testing/sim_io_card.hpp>
#include <vtr/sim/world.hpp>

namespace sdio = vtr::sdio;

int main() {
  vtr::sim::world world; // its time passes at once
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  sdio::testing::sim_io_card card;
  sdio::testing::sim_io_host socket(card); // the controller: on a board, hal/sdhci

  sdio::bus bus(loop, socket);
  vtr::exec::run(loop, io_card_facts::show(bus, std::printf), world, socket);

  card.removed = true;
  vtr::exec::run(loop, io_card_facts::show(bus, std::printf), world, socket);
}
