// The plant pot on a PC that has nothing else on it. examples/plant-pot boots it.
#include "pc_board.hpp"
#include "plant_pot.hpp"

int vtr::platform::app_main() noexcept try {
  static pc_board<vtr::e1000::e1000e_chip> board; // one with an Intel network card
  run_plant_pot(board);                           // until the power is off
  return 0;
} catch (const vtr::failure& failed) { // no such card
  print("%s\n", failed.what());
  return 1;
}
