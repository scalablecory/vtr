// Shows what card is in the slot, slowly and at high speed, and then what an empty slot says.
// The card is a simulated one.
#include "card_facts.hpp"

#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sd/high_speed.hpp>
#include <vtr/sd/testing/sim_card.hpp>
#include <vtr/sim/world.hpp>

namespace sd = vtr::sd;

int main() {
  vtr::sim::world world; // its time passes at once
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  sd::testing::sim_card in_slot({.blocks = 65536});
  in_slot.block(0)[510] = std::byte{0x55};
  in_slot.block(0)[511] = std::byte{0xaa};
  sd::testing::sim_host slot(in_slot); // the controller: on a board, a driver from hal/

  sd::card card(slot, loop);
  vtr::exec::run(loop, card_facts::show(card, std::printf), world, slot);

  sd::high_speed_card fast(slot, loop); // for a controller that can do it
  vtr::exec::run(loop, card_facts::show(fast, std::printf), world, slot);

  in_slot.removed = true;
  vtr::exec::run(loop, card_facts::show(fast, std::printf), world, slot);
}
