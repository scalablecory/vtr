// A machine in a network that gives IPv6 addresses out by DHCPv6 asks for one, uses it for two
// hours and gives it back. The network exists only in this program, where time is a number.
#include "small_office6.hpp"

#include <cstdio>
#include <vtr/coro/when_all.hpp>
#include <vtr/dhcp6/dhcp6.hpp>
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
      : dhcp6_host_adapter(machine), loop_(&loop) {}

  // We were given an address, or may keep the one we have for longer.
  void bind(const dhcp6::lease& lease) noexcept {
    dhcp6_host_adapter::bind(lease);
    char address[48] = {}, dns[48] = "none";
    io::format(lease.address, address);
    if (!this->dns().empty())
      io::format(this->dns()[0], dns);
    std::printf("%5.0f s: %s for %u s, name server %s\n", seconds(), address, lease.valid, dns);
  }
  // The address is no longer ours.
  void unbind(const dhcp6::lease& lease) noexcept {
    dhcp6_host_adapter::unbind(lease);
    std::printf("%5.0f s: no address\n", seconds());
  }

private:
  [[nodiscard]] double seconds() const { return static_cast<double>(loop_->now().ns) * 1e-9; }
  vtr::exec::executor* loop_;
};

// The program's own work. The client works beside it, until `stop`.
vtr::task<void> work(vtr::exec::executor& loop, io::cancel_source& stop) {
  co_await loop.sleep_for(vtr::time::seconds(7200));
  stop.request_cancel();
}

vtr::task<void> machine_life(vtr::net::stack& machine, vtr::exec::executor& loop,
                             vtr::random::key secret) {
  auto socket = vtr::net::legacy::udp6_bind(machine, dhcp6::client_port);
  if (!socket)
    co_return;
  vtr::paged_buffer_pool<> buffers{2048};
  telling_host host(machine, loop);
  dhcp6::client client(*socket, loop, host, machine.mac(), buffers, {.seed = secret});
  vtr::net::report_router_flags(machine, client);

  io::cancel_source stop;
  co_await vtr::when_all(client.run(stop.token()), work(loop, stop));
  machine.set_router_flags_hook(nullptr, nullptr); // the client ends here, the machine goes on
}

} // namespace

int main() {
  small_office6 office;
  const bool ran = office.run(machine_life(office.machine, office.loop, vtr::random::key{1, 2}));
  std::printf("addresses given back: %u\n", office.server.releases);
  return ran ? 0 : 1;
}
