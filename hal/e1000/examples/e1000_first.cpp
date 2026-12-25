// A tester for network sockets. Here the PC is a simulated one, with a router on its cable.
#include "card_bench.hpp"
#include "socket_check.hpp"

#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/io/address.hpp>

namespace {

vtr::task<void> test_socket(bench& on) {
  switch (co_await check_socket(on.card, on.buffers, on.time, home_router)) {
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
}

vtr::task<void> go_through_the_house(bench& on) {
  try {
    // The first card of its kind in this PC. It wakes the program by the message of line 0.
    on.card.start(on.pc.first(e1000::is_card<e1000::e1000e_chip>), {.interrupt = on.pc.line(0)});
    std::printf("our card is %s\n", vtr::io::text(on.card.mac()).c_str());
    co_await test_socket(on);
    on.router.answers = false; // somebody switches the router off
    co_await test_socket(on);
    on.pc.unplug_cable(); // and pulls the cable out
    co_await test_socket(on);
  } catch (const vtr::failure& failed) {
    std::printf("the card: %s\n", failed.what());
  }
}

} // namespace

int main() {
  bench on;
  on.run(go_through_the_house(on));
}
