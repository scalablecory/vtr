// The fridge on your PC, until Ctrl-C. Its network is Linux, at the other end of the TAP device
// tap0.
#include "fridge.hpp"
#include "tap_board.hpp"

#include <exception>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>

int main() try {
  static tap_board board("tap0");
  static net::machine net(board, {.hostname = "fridge-3"});
  net::run(net, [](auto& on) { return keep_cold(on, board.off()); });
  std::println("the fridge is off");
} catch (const std::exception& e) { // no such device, or it is not up
  std::println("{}", e.what());
  return 1;
}
