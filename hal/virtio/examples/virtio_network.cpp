// A virtual machine without an operating system gets on the network: its network card, a
// network stack on it, and an address from the DHCP server.
#include "machine.hpp"

#include <vtr/dhcp/dhcp.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/io/link_change.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/virtio/card.hpp>

// guide: network
namespace virtio = vtr::virtio;
namespace net = vtr::net;
using card_type = virtio::card<pc_type, vtr::exec::executor>;

// Your program goes here. This one waits for the address, 30 seconds at most, and tells it.
vtr::task<void> work(net::stack& stack, vtr::exec::executor& loop,
                     void (*tell)(vtr::io::ipv4_address)) {
  const auto latest = loop.now() + vtr::time::seconds(30);
  while (stack.interface().address.is_any() && loop.now() < latest)
    (void)co_await loop.sleep_for(vtr::time::milliseconds(50));
  tell(stack.interface().address);
}

// Tells the DHCP client when the cable goes in or out. Throws when the card itself is gone.
vtr::task<void> watch_cable(card_type& card, auto& address, vtr::exec::executor& loop,
                            vtr::io::cancel_token stop) {
  while (const auto in = co_await vtr::io::link_change(card, loop, stop))
    address.link_changed(*in);
}

// The program beside the DHCP client, which gives the address back when the program ends.
vtr::task<void> with_address(net::stack& stack, card_type& card, vtr::buffer_pool& buffers,
                             vtr::exec::executor& loop, vtr::random::key secret,
                             void (*tell)(vtr::io::ipv4_address)) {
  auto socket = net::legacy::udp_bind(stack, vtr::dhcp::client_port);
  if (!socket)
    co_return; // somebody else has the client's port
  net::dhcp_host_adapter host(stack);
  vtr::dhcp::client address(*socket, loop, host, card.mac(), buffers, {.seed = secret});
  vtr::io::cancel_source stop;
  co_await vtr::exec::when_any(stop, work(stack, loop, tell), address.run(stop.token()),
                               watch_cable(card, address, loop, stop.token()));
}

vtr::task<void> machine_life(net::stack& stack, card_type& card, vtr::buffer_pool& buffers,
                             vtr::exec::executor& loop, vtr::random::key secret,
                             void (*tell)(vtr::io::ipv4_address)) {
  net::attach_device(stack, card); // what the stack sends goes to the card,
  vtr::io::cancel_source unplug;   // and receive_loop brings what the card receives
  co_await vtr::exec::when_any(unplug, with_address(stack, card, buffers, loop, secret, tell),
                               net::receive_loop(stack, card, buffers, unplug.token()));
}

// Runs until the program ends, once in the machine's life. `line` is the message that the card
// sends when a frame has come. The two secrets come from the machine's entropy. Throws when there
// is no card, or when it fails.
void run_on_network(vm_machine& m, vtr::machine::msi_message line, vtr::random::key stack_secret,
                    vtr::random::key dhcp_secret, void (*tell)(vtr::io::ipv4_address)) {
  static vtr::paged_buffer_pool<> buffers{2048}; // one frame each; up to 256 wait in the card
  static card_type card(m.pc, m.loop, buffers);  // 32 KB, too large for most stacks
  card.start(m.pc.first(virtio::is_card), {.interrupt = line});

  net::protocol_stack<net::stack_protocols{.tcp = false}> stack(
      {.secret = stack_secret, .mac = card.mac()}, {.connections = 0, .listeners = 0},
      vtr::time::clock_ref(m.clock), buffers, {});
  vtr::exec::run(m.loop, machine_life(stack, card, buffers, m.loop, dhcp_secret, tell), m.idle,
                 m.interrupts, card, stack);
  card.shutdown(); // it is static, and would go on writing into the buffers
}
// guide: end
