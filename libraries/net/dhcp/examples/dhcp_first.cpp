// A machine without an address asks the network for one, uses it for two hours and gives it
// back. The network, with its DHCP server, exists only in this program, where time is a number.
#include "small_server.hpp"

#include <cstdio>
#include <vtr/coro/when_all.hpp>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace dhcp = vtr::dhcp;
namespace io = vtr::io;

namespace {

// guide: host
// Gives each address to the machine's network stack, and tells about it.
class telling_host : public vtr::net::dhcp_host_adapter {
public:
  telling_host(vtr::net::stack& machine, vtr::exec::executor& loop)
      : dhcp_host_adapter(machine), loop_(&loop) {}

  // We have an address, or may keep the one we have for longer.
  void bind(const dhcp::lease_info& lease) noexcept {
    dhcp_host_adapter::bind(lease);
    char address[16] = {}, router[16] = {}, dns[16] = {};
    io::format(lease.address, address);
    io::format(lease.router, router);
    io::format(lease.dns, dns);
    std::printf("%6.0f s: %s/%d for %lld s, router %s, name server %s\n", seconds(), address,
                lease.prefix_length, static_cast<long long>(lease.lease_time.ns / 1'000'000'000),
                router, dns);
  }
  // The address is no longer ours.
  void unbind() noexcept {
    dhcp_host_adapter::unbind();
    std::printf("%6.0f s: no address\n", seconds());
  }

private:
  [[nodiscard]] double seconds() const { return static_cast<double>(loop_->now().ns) * 1e-9; }
  vtr::exec::executor* loop_;
};
// guide: end

// guide: program
// The program: it works for two hours. The client works beside it, until `stop`.
vtr::task<void> work(vtr::exec::executor& loop, io::cancel_source& stop) {
  co_await loop.sleep_for(vtr::time::seconds(7200));
  stop.request_cancel();
}

vtr::task<void> machine_life(vtr::net::stack& machine, vtr::exec::executor& loop,
                             vtr::random::key secret) {
  auto socket = vtr::net::legacy::udp_bind(machine, dhcp::client_port);
  if (!socket)
    co_return;
  vtr::paged_buffer_pool<> buffers{2048};
  telling_host host(machine, loop);
  dhcp::client client(*socket, loop, host, machine.mac(), buffers,
                      {.seed = secret, .hostname = "coffee-machine"});
  vtr::net::report_address_loss(machine, client);

  io::cancel_source stop;
  co_await vtr::when_all(client.run(stop.token()), work(loop, stop));
}
// guide: end

} // namespace

int main() {
  vtr::net::testing::sim_network net;
  small_server server;
  io::cancel_source close;
  net.ex.spawn(server.run(net.add_host(1).net, close.token()));

  auto& machine = net.add_host(2, false).net; // no address yet
  const bool ran = net.run(machine_life(machine, net.ex, vtr::random::key{1, 2}),
                           vtr::time::seconds(10'000));

  std::printf("addresses given back: %u\n", server.releases);
  close.request_cancel();
  return ran && net.run_until([&] { return net.ex.stats().live_tasks == 0; }) ? 0 : 1;
}
