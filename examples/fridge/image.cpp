// The fridge as an image: it boots on a PC with an Intel network card and nothing else on it.
#include "fridge.hpp"
#include "pc_board.hpp"

#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>

// guide: image
int vtr::platform::app_main() noexcept try {
  static pc_board<e1000::e1000e_chip> pc; // its clock, interrupts, entropy and PCI bus
  static net::machine net(pc, {.hostname = "fridge-3"});
  fridge inside([](std::string_view line) { pc.tell(line); });
  net::run(net, [&](auto& on) { return report(on, inside); });
  return 0;
} catch (const failure& e) { // no card
  print("%s\n", e.what());
  return 1;
}
// guide: end
