// Waits for an address, says why there is none, and asks again at once when the cable is back:
// until Ctrl-C. The network is Linux, at the other end of the TAP device tap0.
#include "address_watch.hpp"

#include <cstdio>
#include <vtr/desk/board.hpp>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/io/link_change.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace dhcp = vtr::dhcp;
namespace io = vtr::io;

// guide: life
// Tells the client when the cable is pulled out or put in: it sees neither by itself.
template <class Client, class Card>
vtr::task<void> watch_cable(Client& client, Card& card, vtr::exec::executor& loop,
                            io::cancel_token stop) {
  while (const auto in = co_await io::link_change(card, loop, stop))
    client.link_changed(*in);
}

vtr::task<int> machine_life(vtr::net::stack& machine, auto& card, vtr::exec::executor& loop,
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
                               watch_cable(client, card, loop, all.token()));
  co_return 0;
}
// guide: end

int main() try {
  vtr::desk::board board("tap0");
  vtr::paged_buffer_pool<> frames{2048};
  auto card = board.make_card(frames);
  vtr::net::protocol_stack<vtr::net::stack_protocols{.tcp = false}> machine(
      {.secret = vtr::random::make_key(board.entropy()), .mac = card.mac()},
      {.connections = 0, .listeners = 0}, board.loop(), frames, {});
  vtr::net::attach_device(machine, card);
  io::cancel_source over;
  board.loop().spawn(vtr::net::receive_loop(machine, card, frames, over.token()));

  const int status =
      vtr::exec::run(board.loop(),
                     machine_life(machine, card, board.loop(),
                                  vtr::random::make_key(board.entropy()), board.off()),
                     board, machine);
  over.request_cancel();
  vtr::exec::drain(board.loop(), board, machine);
  return status;
} catch (const vtr::io_failure&) {
  return 1; // there is no such device, or it is not up: the board has said so
}
