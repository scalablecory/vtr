// Waits for an IPv6 address, says why there is none, and asks again at once when the cable is
// back: until Ctrl-C. The network is Linux, at the other end of the TAP device tap0.
#include "address_watch6.hpp"
#include "tap_machine.hpp"

#include <cstdio>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/io/link_change.hpp>
#include <vtr/net/legacy.hpp>

namespace dhcp6 = vtr::dhcp6;
namespace io = vtr::io;

// guide: life
// Tells the client when the cable is pulled out or put in: it sees neither by itself.
template <class Client, class Cable>
vtr::task<void> watch_cable(Client& client, Cable& cable, vtr::exec::executor& loop,
                            io::cancel_token stop) {
  while (const auto in = co_await io::link_change(cable, loop, stop))
    client.link_changed(*in);
}

vtr::task<int> machine_life(vtr::net::stack& machine, auto& cable, vtr::exec::executor& loop,
                            vtr::random::key secret, io::cancel_token stop) {
  auto socket = vtr::net::legacy::udp6_bind(machine, dhcp6::client_port);
  if (!socket) {
    std::puts("the network stack has no IPv6, or another part of the program has the port");
    co_return 1;
  }
  vtr::paged_buffer_pool<> buffers{2048};
  tidy_host host(machine);
  dhcp6::client client(*socket, loop, host, machine.mac(), buffers, {.seed = secret});
  vtr::net::report_router_flags(machine, client);

  io::linked_cancel_source all(stop); // or when one of the three ends by an exception
  co_await vtr::exec::when_all(all.source(), client.run(all.token()),
                               report(client, loop, all.token()),
                               watch_cable(client, cable, loop, all.token()));
  co_return 0;
}
// guide: end

int main() {
  tap_machine machine("tap0", {{0x02, 0x00, 0x00, 0x00, 0x00, 0x02}});
  io::cancel_source stop;
  return machine.run(
      machine_life(machine.net, machine.cable, machine.loop, machine.secret(), stop.token()), stop);
}
