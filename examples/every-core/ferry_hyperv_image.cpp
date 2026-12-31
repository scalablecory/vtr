// The ferry on all processors of a virtual machine of Hyper-V, until "Shut Down" in Hyper-V
// Manager.
#include "ferry.hpp"

#include <string_view>
#include <vtr/hyperv_board/board.hpp>
#include <vtr/net_config/every_core.hpp>
#include <vtr/net_config/name_on_machine.hpp>
#include <vtr/platform/multicore_board.hpp>
#include <vtr/platform/platform.hpp>

int vtr::platform::app_main() noexcept try {
  const auto say = [](std::string_view line) { // on the serial port
    write(line.data(), line.size());
    write("\n");
  };
  bool restart = false;
  {
    multicore<vtr::hyperv::board> board(say);
    shared_ferry boat;
    net::run_on_every_core(
        board, {.hostname = "ferry"},
        [](auto& net, auto& it, auto& desk) { return sell_tickets(net, it, desk); }, boat,
        net::one_each<ticket_desk>());
    board.tell_shares(); // how evenly the host divided the frames
    restart = board.wants_restart();
  } // the host is told goodbye
  if (restart)
    reset();
  return 0;
} catch (const vtr::failure& failed) { // another hypervisor
  print("%s\n", failed.what());
  return 1;
}
