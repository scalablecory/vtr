// The plant pot on your desk: its network cable ends in Linux, as the device tap0.
#include "plant_pot.hpp"

#include <vtr/desk/board.hpp>

int main() try {
  vtr::desk::board board("tap0");
  run_plant_pot(board); // until Ctrl-C
  return 0;
} catch (const vtr::failure&) { // no such device, or it is down: the board has said so
  return 1;
}
