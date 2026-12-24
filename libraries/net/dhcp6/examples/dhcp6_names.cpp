// Learns the name servers in a network whose machines make their own addresses, and learns them
// again when they may have changed.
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

// guide: host
// Hands on the name servers, each time that a server tells them.
class name_server_host : public vtr::net::dhcp6_host_adapter {
public:
  explicit name_server_host(small_office6& office)
      : dhcp6_host_adapter(office.machine), office_(&office) {}

  void configure(const dhcp6::other_config& settings) noexcept {
    dhcp6_host_adapter::configure(settings);
    for (const io::ipv6_address& server : dns()) { // your resolver's set_servers goes here
      char address[48] = {};
      io::format(server, address);
      std::printf("%6.0f s: ask %s for names\n", office_->seconds(), address);
    }
  }

private:
  small_office6* office_;
};
// guide: end

vtr::task<void> work(small_office6& office, io::cancel_source& stop) {
  co_await office.loop.sleep_for(vtr::time::seconds(172'000));
  stop.request_cancel();
}

vtr::task<void> machine_life(small_office6& office) {
  auto socket = vtr::net::legacy::udp6_bind(office.machine, dhcp6::client_port);
  if (!socket)
    co_return;
  vtr::paged_buffer_pool<> buffers{2048};
  name_server_host host(office);
  dhcp6::client client(*socket, office.loop, host, office.machine.mac(), buffers,
                       {.seed = vtr::random::key{1, 2}});
  vtr::net::report_router_flags(office.machine, client);
  io::cancel_source stop;
  co_await vtr::when_all(client.run(stop.token()), work(office, stop));
  office.machine.set_router_flags_hook(nullptr, nullptr);
}

} // namespace

int main() {
  small_office6 office;
  office.managed = false; // the router says: not for an address,
  office.other = true;    // but for the rest
  return office.run(machine_life(office), vtr::time::seconds(200'000)) ? 0 : 1;
}
