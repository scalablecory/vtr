// The fridge on your PC, until Ctrl-C. Its network is Linux, at the other end of the TAP device
// tap0.
#include "fridge.hpp"

#include <vtr/desk/board.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>

int main() try {
  desk::board board("tap0"); // your PC; the fridge itself has another board
  net::machine net(board, {.hostname = "fridge-3"});
  net::run(net, [&](auto& on) { return keep_cold(on, board.off()); });
  std::println("the fridge is off");
} catch (const failure&) {
  return 1; // no such device, or it is not up: the board has said so
}
