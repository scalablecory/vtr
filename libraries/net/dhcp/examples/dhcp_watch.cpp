// Waits for an address, says why there is none, and asks again at once when the cable is back:
// until Ctrl-C. The network is Linux, at the other end of the TAP device tap0.
#include "address_watch.hpp"
#include "tap_machine.hpp"

#include <cstdio>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/io/link_change.hpp>
#include <vtr/net/legacy.hpp>

namespace dhcp = vtr::dhcp;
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
  auto socket = vtr::net::legacy::udp_bind(machine, dhcp::client_port);
  if (!socket) {
    std::puts("another part of the program has the client's port already");
    co_return 1;
  }
  vtr::paged_buffer_pool<> buffers{2048};
  address_watch address(machine, loop);
  dhcp::client client(*socket, loop, address, machine.mac(), buffers,
                      {.seed = secret, .hostname = "coffee-machine"});
  vtr::net::report_address_loss(machine, client);

  io::linked_cancel_source all(stop); // or when one of the three ends by an exception
  co_await vtr::exec::when_all(all.source(), client.run(all.token()),
                               report(client, address, loop, all.token()),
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
