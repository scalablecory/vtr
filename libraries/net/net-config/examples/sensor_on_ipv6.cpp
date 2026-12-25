// A sensor that needs the network for a moment: it waits for an IPv6 address, half a minute at
// most, and tells which name servers it may ask. In three networks.
#include <cstdio>
#include <vtr/exec/when_all.hpp>
#include <vtr/net_config/any_address6.hpp>
#include <vtr/net_config/testing/office.hpp>

namespace io = vtr::io;
namespace net = vtr::net;
using net::testing::office;

// guide: wait
vtr::task<void> send_reading(net::any_address6& address, io::cancel_source& done) {
  const auto ready = co_await address.wait_for_address(vtr::time::seconds(30), done.token());
  const net::address_state6 now = address.now();
  if (ready) {
    std::printf("  from %s (%s)\n", io::text(*ready).c_str(),
                now.from_server ? "a server's" : "our own");
    for (const io::ipv6_address& server : now.name_servers)
      std::printf("  names from %s\n", io::text(server).c_str());
    // ... send it ...
  } else {
    std::printf("  no network: %s\n", describe(now.trouble));
  }
  done.request_cancel(); // the address is not needed any longer
}

vtr::task<void> sensor(net::stack& machine, vtr::exec::executor& loop, vtr::random::key secret) {
  net::any_address6 address(machine, loop, {.seed = secret});
  io::cancel_source done;
  co_await vtr::exec::when_all(done, address.run(done.token()), send_reading(address, done));
}
// guide: end

bool test(const char* what, office::router router, std::uint8_t name_servers) {
  std::puts(what);
  office office;
  office.router6 = router;
  office.router_name_servers = name_servers;
  office.loop.spawn(sensor(office.machine, office.loop, vtr::random::key{1, 2}));
  return office.run_to_the_end();
}

int main() {
  bool ran = test("a router and a DHCPv6 server", office::router::managed, 0);
  ran &= test("a router alone", office::router::prefix, 1);
  ran &= test("no IPv6 around", office::router::none, 0);
  return ran ? 0 : 1;
}
