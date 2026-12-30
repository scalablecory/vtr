// The ferry on all processor cores of a PC that has nothing else on it, until the power is off.
#include "ferry.hpp"
#include "pc_board.hpp"

#include <vtr/net_config/every_core.hpp>
#include <vtr/net_config/name_on_machine.hpp>
#include <vtr/platform/multicore_board.hpp>

int vtr::platform::app_main() noexcept try {
  static multicore<pc_board<e1000::e1000e_chip, mmio_again>> board; // an Intel network card
  shared_ferry boat;
  net::run_on_every_core(
      board, {.hostname = "ferry"},
      [](auto& net, auto& it, auto& desk) { return sell_tickets(net, it, desk); }, boat,
      net::one_each<ticket_desk>());
  return 0;
} catch (const vtr::failure& failed) { // no such card
  print("%s\n", failed.what());
  return 1;
}
