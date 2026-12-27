// The fridge for a home as an image: it boots on a PC with an Intel network card and nothing else on
// it, and finds by itself where to report.
#include "home.hpp"
#include "pc_board.hpp"

#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/net_config/service_browser.hpp>

int vtr::platform::app_main() noexcept try {
  static pc_board<e1000::e1000e_chip> pc;
  static net::machine net(pc, {.hostname = "fridge-3"});
  fridge inside([](std::string_view line) { pc.tell(line); });
  net::run(net, [&](auto& on) { return live_at_home(on, inside); });
  return 0;
} catch (const failure& e) { // no card
  print("%s\n", e.what());
  return 1;
}
