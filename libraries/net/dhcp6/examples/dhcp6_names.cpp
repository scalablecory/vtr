// Learns the name servers in a network whose machines make their own addresses, and learns them
// again when they may have changed.
#include "address_watch6.hpp"
#include "small_office6.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace dhcp6 = vtr::dhcp6;
namespace io = vtr::io;

namespace {

// guide: host
// Hands the name servers to `resolver`, a dns::resolver over IPv6 for instance. That forgets
// all answers when it is given servers, so it gets them all in one call, and only new ones.
template <class Resolver>
class name_server_host : public tidy_host {
public:
  name_server_host(vtr::net::stack& machine, Resolver& resolver)
      : tidy_host(machine), resolver_(&resolver) {}

  void configure(const dhcp6::other_config& settings) noexcept {
    tidy_host::configure(settings);
    std::array<io::ipv6_endpoint, dhcp6::max_dns_servers> servers{};
    std::ranges::transform(dns(), servers.begin(),
                           [](const io::ipv6_address& a) { return io::ipv6_endpoint{a, 53}; });
    if (dns().empty() || servers == known_)
      return; // a server that names none takes away none
    known_ = servers;
    resolver_->set_servers(std::span(servers).first(dns().size()));
  }

private:
  Resolver* resolver_;
  std::array<io::ipv6_endpoint, dhcp6::max_dns_servers> known_{};
};
// guide: end

// In the place of a resolver.
struct telling_resolver {
  small_office6* office;
  void set_servers(std::span<const io::ipv6_endpoint> servers) const noexcept {
    std::printf("%6.0f s: ask for names:", office->seconds());
    for (const io::ipv6_endpoint& server : servers) {
      char address[48] = {};
      io::format(server.address(), address);
      std::printf(" %s", address);
    }
    std::printf("\n");
  }
};

vtr::task<void> work(small_office6& office, io::cancel_source& stop) {
  using vtr::time::seconds;
  (void)co_await office.loop.sleep_for(seconds(100'000), stop.token());
  std::printf("%6.0f s: (the network gets a third name server)\n", office.seconds());
  office.server.name_servers = 3;
  (void)co_await office.loop.sleep_for(seconds(100'000), stop.token());
  std::printf("%6.0f s: (its server names none any more)\n", office.seconds());
  office.server.name_servers = 0;
  (void)co_await office.loop.sleep_for(seconds(100'000), stop.token());
  stop.request_cancel();
}

vtr::task<void> machine_life(small_office6& office) {
  auto socket = vtr::net::legacy::udp6_bind(office.machine, dhcp6::client_port);
  if (!socket)
    co_return;
  vtr::paged_buffer_pool<> buffers{2048};
  telling_resolver resolver{&office};
  name_server_host host(office.machine, resolver);
  dhcp6::client client(*socket, office.loop, host, office.machine.mac(), buffers,
                       {.seed = vtr::random::key{1, 2}});
  vtr::net::report_router_flags(office.machine, client);
  io::cancel_source stop;
  co_await vtr::exec::when_all(stop, client.run(stop.token()), work(office, stop));
}

} // namespace

int main() {
  small_office6 office;
  office.managed = false; // the router says: not for an address,
  office.other = true;    // but for the rest
  office.server.name_servers = 2;
  return office.run(machine_life(office), vtr::time::seconds(400'000)) ? 0 : 1;
}
