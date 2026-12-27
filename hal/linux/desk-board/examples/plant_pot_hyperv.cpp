// The plant pot as a virtual machine of Hyper-V. examples/plant-pot makes its image.
#include "plant_pot.hpp"

#include <vtr/hyperv_board/board.hpp>
#include <vtr/platform/platform.hpp>

int vtr::platform::app_main() noexcept try {
  const auto say = [](std::string_view line) { // on the serial port
    write(line.data(), line.size());
    write("\n");
  };
  bool restart = false;
  {
    vtr::hyperv::board board(say);
    run_plant_pot(board); // until "Shut Down" in Hyper-V Manager
    restart = board.wants_restart();
  } // the host is told goodbye
  if (restart)
    reset();
  return 0;
} catch (const vtr::failure& failed) { // another hypervisor
  print("%s\n", failed.what());
  return 1;
}
