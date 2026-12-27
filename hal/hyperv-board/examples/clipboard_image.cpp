// The clipboard of clipboard.hpp in an image, on the real hypervisor. examples/clipboard boots it.
#include "clipboard.hpp"

#include <vtr/core/failure.hpp>
#include <vtr/hyperv_board/board.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>

// `restart` is the platform's and does not return: vtr::platform::reset(). What this returns is
// what app_main returns, and then the machine is off.
int clipboard_machine(hv::board::print_line print, void (*restart)()) try {
  auto wish = hv::power_wish::off;
  {
    hv::board board(print);
    vtr::net::machine net(board, {.hostname = "clip"});
    wish = vtr::net::run(net, [&](auto& on) { return share_clipboard(on, board.vm()); });
  } // the network is told goodbye, and the host that nobody uses its bus
  if (wish == hv::power_wish::restart)
    restart();
  return 0;
} catch (const vtr::failure& failed) { // another hypervisor, or no memory
  print(failed.what());
  return 1;
}
