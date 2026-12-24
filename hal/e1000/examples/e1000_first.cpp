// A tester for network sockets. Here the card is a register model, with a router on its cable.
#include "card_bench.hpp"
#include "socket_check.hpp"

#include <cstdio>
#include <vtr/core/failure.hpp>

namespace {

vtr::task<void> test_socket(bench& on) {
  try {
    switch (co_await check_socket(on.card, on.buffers, on.loop, home_router)) {
    case socket_state::good:
      std::puts("the socket is good: the router answers");
      break;
    case socket_state::nobody_answers:
      std::puts("there is a network, but no router answers");
      break;
    case socket_state::dead:
      std::puts("the socket is dead, or the cable is");
      break;
    }
  } catch (const vtr::failure& failed) {
    std::printf("the card fails: %s\n", failed.what());
  }
}

} // namespace

int main() {
  e1000::testing::host_dma dma; // the way the card reaches memory
  nic chip(dma);
  static bench on{.chip = chip, .dma = dma};
  if (!on.start()) {
    std::puts("the card does not start");
    return 1;
  }
  const auto mac = on.card.mac().bytes;
  std::printf("our card is %02x:%02x:%02x:%02x:%02x:%02x\n", mac[0], mac[1], mac[2], mac[3], mac[4],
              mac[5]);

  on.run(test_socket(on));

  on.cable.answers = false; // somebody switches the router off
  on.run(test_socket(on));

  chip.set_link(false); // and pulls the cable out
  (void)on.card.link_changed();
  on.run(test_socket(on));

  on.card.shutdown(); // `on` outlives the chip that it uses
  return 0;
}
