// A machine in a network that gives IPv6 addresses out by DHCPv6 asks for one, keeps it until
// Ctrl-C and gives it back. The network is Linux, with a router's advertisements and a DHCPv6
// server, at the other end of the TAP device tap0.
#include <cstdio>
#include <vtr/desk/board.hpp>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace dhcp6 = vtr::dhcp6;
namespace io = vtr::io;

// Gives each address to the machine's network stack, and tells of it.
struct telling_host : vtr::net::dhcp6_host_adapter {
  explicit telling_host(vtr::net::stack& stack) : dhcp6_host_adapter(stack), machine(&stack) {}
  telling_host(const telling_host&) = delete;
  telling_host& operator=(const telling_host&) = delete;
  ~telling_host() { machine->set_router_flags_hook(nullptr, nullptr); } // see below
  // We were given an address, or may keep the one that we have for longer.
  void bind(const dhcp6::lease& lease) noexcept {
    dhcp6_host_adapter::bind(lease);
    std::printf("this machine is %s for %u s\n", io::text(lease.address).c_str(), lease.valid);
    for (const io::ipv6_address& server : dns())
      std::printf("  names: %s\n", io::text(server).c_str());
    std::fflush(stdout);
  }
  // The address is no longer ours.
  void unbind(const dhcp6::lease& lease) noexcept {
    dhcp6_host_adapter::unbind(lease);
    std::puts("this machine has no address");
    std::fflush(stdout);
  }
  vtr::net::stack* machine;
};

vtr::task<int> machine_life(vtr::net::stack& machine, vtr::exec::executor& loop,
                            vtr::random::key secret, io::cancel_token stop) {
  auto socket = vtr::net::legacy::udp6_bind(machine, dhcp6::client_port);
  if (!socket) {
    std::puts("the network stack has no IPv6, or another part of the program has the port");
    co_return 1;
  }
  vtr::paged_buffer_pool<> buffers{2048};
  telling_host host(machine);
  dhcp6::client client(*socket, loop, host, machine.mac(), buffers, {.seed = secret});
  // When the router says something new: the stack tells the client, until the host goes.
  vtr::net::report_router_flags(machine, client);

  co_await client.run(stop); // and your program beside it, in a vtr::exec::when_all
  co_return 0;
}

int main() try {
  // In an image, your board's card, clock and entropy are in the place of these.
  vtr::desk::board board("tap0");
  vtr::paged_buffer_pool<> frames{2048};
  auto card = board.make_card(frames);
  const auto secret = [&] { return vtr::random::make_key(board.entropy()); };

  // The machine: a network stack on the card, and a loop that gives it what the card receives.
  // It has the address that every one gives itself for its neighbors alone, and room for three.
  vtr::net::protocol_stack<vtr::net::stack_protocols{.tcp = false, .ipv6 = true}> machine(
      {.secret = secret(), .mac = card.mac()},
      {.connections = 0, .listeners = 0, .ipv6_addresses = 4},
      {.stable_secret = secret(), .reassembly = frames}, board.loop(), frames, {});
  vtr::net::attach_device(machine, card);
  io::cancel_source over;
  board.loop().spawn(vtr::net::receive_loop(machine, card, frames, over.token()));

  std::puts("waiting for a router's word");
  std::fflush(stdout);
  const int status = vtr::exec::run(board.loop(),
                                    machine_life(machine, board.loop(), secret(),
                                                 board.off()), // which Ctrl-C and `kill` request
                                    board, machine);
  over.request_cancel();
  vtr::exec::drain(board.loop(), board, machine);
  return status;
} catch (const vtr::io_failure&) {
  return 1; // there is no such device, or it is not up: the board has said so
}
