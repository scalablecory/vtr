// A machine that nobody gives an address takes one that is free, and has it until Ctrl-C. The
// others on its cable are Linux, at the other end of the TAP device tap0.
#include "tap_machine.hpp"

#include <cstdio>
#include <vtr/linklocal/agent.hpp>
#include <vtr/linklocal/arp.hpp>
#include <vtr/net/host_adapters.hpp>

namespace io = vtr::io;
namespace linklocal = vtr::linklocal;

void tell(const char* what, io::ipv4_address address) {
  std::printf("%s %s\n", what, io::text(address).c_str());
  std::fflush(stdout);
}

// Gives each address to the stack, and tells of it.
struct telling_host : vtr::net::link_local_host_adapter {
  using link_local_host_adapter::link_local_host_adapter;
  void bind(io::ipv4_address address) noexcept {
    link_local_host_adapter::bind(address);
    tell("this machine is", address);
  }
};
using agent = linklocal::agent<vtr::exec::executor, telling_host>;

template <class Card>
vtr::task<int> machine_life(vtr::net::stack& machine, Card& card, vtr::exec::executor& loop,
                            vtr::random::key secret, io::cancel_token stop) {
  telling_host host(machine);
  agent own_address(loop, host, {.seed = secret, .mac = machine.mac()});

  // When another machine takes the address, choose another one.
  machine.set_address_lost_hook([](void* a) noexcept { static_cast<agent*>(a)->lost(); },
                                &own_address);
  // Lets all others hear who has the address, and not only who asked for it.
  vtr::net::attach_device<&linklocal::broadcast_link_local_arp>(machine, card);

  co_await own_address.run(stop); // and your program beside it, in a vtr::exec::when_all
  machine.set_address_lost_hook(nullptr, nullptr);
  co_return 0;
}

int main() {
  constexpr io::mac_address mac{{0x02, 0x00, 0x00, 0x00, 0x00, 0x02}};
  tap_machine machine("tap0", mac);
  tell("this machine asks for", linklocal::first_candidate(mac));
  io::cancel_source stop;
  return machine.run(
      machine_life(machine.net, machine.card, machine.loop, tap_machine::secret(), stop.token()),
      stop);
}
