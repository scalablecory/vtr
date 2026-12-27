// A coffee machine without an address asks its network for one, keeps it until Ctrl-C and gives
// it back. The network is Linux, with a DHCP server, at the other end of the TAP device tap0.
#include "tap_machine.hpp"

#include <cstdio>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>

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

int main() {
  tap_machine machine("tap0", {{0x02, 0x00, 0x00, 0x00, 0x00, 0x02}});
  std::puts("asking for an address");
  std::fflush(stdout);
  io::cancel_source stop;
  return machine.run(machine_life(machine.net, machine.loop, machine.secret(), stop.token()), stop);
}
