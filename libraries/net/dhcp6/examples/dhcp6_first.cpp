// A machine in a network that gives IPv6 addresses out by DHCPv6 asks for one, uses it for two
// hours and gives it back. The network exists only in this program, where time is a number.
#include "small_office6.hpp"

#include <cstdio>
#include <optional>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace dhcp6 = vtr::dhcp6;
namespace io = vtr::io;

namespace {

// Gives each address to the machine's network stack, and tells about it.
class telling_host : public vtr::net::dhcp6_host_adapter {
public:
  telling_host(vtr::net::stack& machine, vtr::exec::executor& loop)
      : dhcp6_host_adapter(machine), machine_(&machine), loop_(&loop) {}
  // Leaves the machine without the client, and without an address that nobody renews.
  ~telling_host() {
    machine_->set_router_flags_hook(nullptr, nullptr); // report_router_flags set it
    if (lease_)
      unbind(dhcp6::lease(*lease_)); // the client ended by an exception
  }

  // We were given an address, or may keep the one we have for longer.
  void bind(const dhcp6::lease& lease) noexcept {
    dhcp6_host_adapter::bind(lease);
    lease_ = lease;
    char address[48] = {}, dns[48] = "none";
    io::format(lease.address, address);
    if (!this->dns().empty())
      dns[io::format(this->dns()[0], dns)] = '\0'; // format writes no end of its own
    std::printf("%5.0f s: %s for %u s, name server %s\n", seconds(), address, lease.valid, dns);
  }
  // The address is no longer ours.
  void unbind(const dhcp6::lease& lease) noexcept {
    dhcp6_host_adapter::unbind(lease);
    lease_.reset();
    std::printf("%5.0f s: no address\n", seconds());
  }

private:
  [[nodiscard]] double seconds() const { return static_cast<double>(loop_->now().ns) * 1e-9; }
  vtr::net::stack* machine_;
  vtr::exec::executor* loop_;
  std::optional<dhcp6::lease> lease_;
};

// The program's own work. The client works beside it, until `stop`.
vtr::task<void> work(vtr::exec::executor& loop, io::cancel_source& stop) {
  (void)co_await loop.sleep_for(vtr::time::seconds(7200), stop.token());
  stop.request_cancel();
}

vtr::task<void> machine_life(vtr::net::stack& machine, vtr::exec::executor& loop,
                             vtr::random::key secret) {
  auto socket = vtr::net::legacy::udp6_bind(machine, dhcp6::client_port);
  if (!socket) {
    std::puts("the network stack has no IPv6, or another part of the program has the port");
    co_return;
  }
  vtr::paged_buffer_pool<> buffers{2048};
  telling_host host(machine, loop); // before the client, so that it goes after it
  dhcp6::client client(*socket, loop, host, machine.mac(), buffers, {.seed = secret});
  vtr::net::report_router_flags(machine, client);

  io::cancel_source stop; // when one of the two ends by an exception, this stops the other
  co_await vtr::exec::when_all(stop, client.run(stop.token()), work(loop, stop));
}

} // namespace

int main() {
  small_office6 office;
  const bool ran = office.run(machine_life(office.machine, office.loop, vtr::random::key{1, 2}));
  std::printf("addresses given back: %u\n", office.server.releases);
  return ran ? 0 : 1;
}
