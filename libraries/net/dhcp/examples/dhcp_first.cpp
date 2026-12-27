// A coffee machine without an address asks its network for one, keeps it until Ctrl-C and gives
// it back. The network is Linux, with a DHCP server, at the other end of the TAP device tap0.
#include <cstdio>
#include <vtr/desk/board.hpp>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace dhcp = vtr::dhcp;
namespace io = vtr::io;

// Gives each address to the machine's network stack, and tells of it.
struct telling_host : vtr::net::dhcp_host_adapter {
  explicit telling_host(vtr::net::stack& stack) : dhcp_host_adapter(stack), machine(&stack) {}
  telling_host(const telling_host&) = delete;
  telling_host& operator=(const telling_host&) = delete;
  ~telling_host() { machine->set_address_lost_hook(nullptr, nullptr); } // see below
  // We have an address, or may keep the one that we have for longer.
  void bind(const dhcp::lease_info& lease) noexcept {
    dhcp_host_adapter::bind(lease);
    std::printf("this machine is %s/%d for %lld s\n", io::text(lease.address).c_str(),
                lease.prefix_length, static_cast<long long>(lease.lease_time.ns / 1'000'000'000));
    std::printf("  the way out: %s, names: %s\n", io::text(lease.router).c_str(),
                io::text(lease.dns).c_str());
    std::fflush(stdout);
  }
  // The address is no longer ours.
  void unbind() noexcept {
    dhcp_host_adapter::unbind();
    std::puts("this machine has no address");
    std::fflush(stdout);
  }
  vtr::net::stack* machine;
};

vtr::task<int> machine_life(vtr::net::stack& machine, vtr::exec::executor& loop,
                            vtr::random::key secret, io::cancel_token stop) {
  auto socket = vtr::net::legacy::udp_bind(machine, dhcp::client_port);
  if (!socket) {
    std::puts("another part of the program has the client's port already");
    co_return 1;
  }
  vtr::paged_buffer_pool<> buffers{2048};
  telling_host host(machine);
  dhcp::client client(*socket, loop, host, machine.mac(), buffers,
                      {.seed = secret, .hostname = "coffee-machine"});
  // When another machine takes the address: the stack tells the client, until the host goes.
  vtr::net::report_address_loss(machine, client);

  co_await client.run(stop); // and your program beside it, in a vtr::exec::when_all
  co_return 0;
}

int main() try {
  // In an image, your board's card, clock and entropy are in the place of these.
  vtr::desk::board board("tap0");
  vtr::paged_buffer_pool<> frames{2048};
  auto card = board.make_card(frames);

  // The machine: a network stack on the card, and a loop that gives it what the card receives.
  vtr::net::protocol_stack<vtr::net::stack_protocols{.tcp = false}> machine(
      {.secret = vtr::random::make_key(board.entropy()), .mac = card.mac()},
      {.connections = 0, .listeners = 0}, board.loop(), frames, {});
  vtr::net::attach_device(machine, card);
  io::cancel_source over;
  board.loop().spawn(vtr::net::receive_loop(machine, card, frames, over.token()));

  std::puts("asking for an address");
  std::fflush(stdout);
  const int status =
      vtr::exec::run(board.loop(),
                     machine_life(machine, board.loop(), vtr::random::make_key(board.entropy()),
                                  board.off()), // which Ctrl-C and `kill` request
                     board, machine);
  over.request_cancel();
  vtr::exec::drain(board.loop(), board, machine);
  return status;
} catch (const vtr::io_failure&) {
  return 1; // there is no such device, or it is not up: the board has said so
}
