// A virtual machine without an operating system gets on the network: its network card, a
// network stack on it, and an address from the DHCP server.
#include "machine.hpp"

#include <array>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/virtio/net.hpp>
#include <vtr/virtio/pci_transport.hpp>

// guide: card
namespace virtio = vtr::virtio;
namespace net = vtr::net;

// The machine's network card, and all that its driver works with.
struct vm_card {
  using driver = virtio::net_device<virtio::pci_transport, hw::identity_dma>;

  virtio::pci_transport registers;
  hw::identity_dma dma;
  alignas(64) std::array<std::byte, driver::memory_needed(256)> rings{};
  vtr::paged_buffer_pool<> buffers{2048}; // one frame each; up to 256 wait in the card
  driver card; // the last member, so that it stops the device before the others go

  // `interrupt` is what the device sends when a frame has come.
  bool start(pci_device& device, const vm_machine& m, vtr::machine::msi_message interrupt) {
    return registers.probe(device, m.bridge, hw::uncached_mmio{}) &&
           registers.set_msix(0, interrupt) &&
           card.init(registers, dma, rings, buffers, {.rx_vector = 0}).has_value();
  }
};
// guide: end

// guide: network
// Your program goes here. This one waits for the address, 30 seconds at most, and tells it.
vtr::task<void> work(net::stack& stack, vtr::exec::executor& loop,
                     void (*tell)(vtr::io::ipv4_address)) {
  const auto latest = loop.now() + vtr::time::seconds(30);
  while (stack.interface().address.is_any() && loop.now() < latest)
    (void)co_await loop.sleep_for(vtr::time::milliseconds(50));
  tell(stack.interface().address);
}

// Once a second: is the cable in, and the card well? A card that has given up reads as a cable
// that is out, and `card.ready()` is then false.
vtr::task<void> watch_cable(vm_card::driver& card, auto& address, vtr::exec::executor& loop,
                            vtr::io::cancel_token stop) {
  while (co_await loop.sleep_for(vtr::time::seconds(1), stop))
    if (const auto up = card.link_changed()) // nothing when all is as before
      address.link_changed(*up);
}

// The program beside the DHCP client, which gives the address back when the program ends.
vtr::task<void> with_address(net::stack& stack, vm_card& vm, vtr::exec::executor& loop,
                             vtr::random::key secret, void (*tell)(vtr::io::ipv4_address)) {
  auto socket = net::legacy::udp_bind(stack, vtr::dhcp::client_port);
  if (!socket)
    co_return; // somebody else has the client's port
  net::dhcp_host_adapter host(stack);
  vtr::dhcp::client address(*socket, loop, host, vm.card.mac(), vm.buffers, {.seed = secret});
  vtr::io::cancel_source stop;
  co_await vtr::exec::when_any(stop, work(stack, loop, tell), address.run(stop.token()),
                               watch_cable(vm.card, address, loop, stop.token()));
}

vtr::task<void> machine_life(net::stack& stack, vm_card& vm, vtr::exec::executor& loop,
                             vtr::random::key secret, void (*tell)(vtr::io::ipv4_address)) {
  net::attach_device(stack, vm.card); // what the stack sends goes to the card,
  vtr::io::cancel_source unplug;      // and receive_loop brings what the card receives
  co_await vtr::exec::when_any(unplug, with_address(stack, vm, loop, secret, tell),
                               net::receive_loop(stack, vm.card, vm.buffers, unplug.token()));
}

// Call it once, with the machine's one card: `vm` keeps the registers that it found first. False
// when the card does not start. The two secrets come from the machine's entropy.
bool run_on(pci_device& device, vm_machine& m, vtr::machine::msi_message interrupt,
            vtr::random::key stack_secret, vtr::random::key dhcp_secret,
            void (*tell)(vtr::io::ipv4_address)) {
  static vm_card vm; // too large for most stacks
  if (!vm.start(device, m, interrupt))
    return false;
  net::protocol_stack<net::stack_protocols{.tcp = false}> stack(
      {.secret = stack_secret, .mac = vm.card.mac()}, {.connections = 0, .listeners = 0},
      vtr::time::clock_ref(m.clock), vm.buffers, {});
  vtr::exec::run(m.loop, machine_life(stack, vm, m.loop, dhcp_secret, tell), m.idle, m.interrupts,
                 vm.card, stack);
  vm.card.shutdown(); // or the card goes on writing into the buffers
  return true;
}
// guide: end
