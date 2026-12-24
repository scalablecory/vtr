// Waits for an address, and says why there is none: once for each way in which a network can
// withhold one.
#include "address_watch6.hpp"
#include "small_office6.hpp"

#include <array>
#include <cstdio>
#include <vtr/coro/when_all.hpp>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace dhcp6 = vtr::dhcp6;
namespace io = vtr::io;

namespace {

// guide: report
// Tells of each address that comes or goes, and without one, why: after 15 s, and then every
// ten minutes.
template <class Client>
vtr::task<void> report(const Client& client, small_office6& office, io::cancel_source& stop) {
  using vtr::time::seconds;
  while (true) {
    const dhcp6::client_stats before = client.stats();
    vtr::time::duration patience = seconds(15);
    while (!co_await wait_for_address(client, office.loop, patience)) {
      std::printf("%6.0f s: %s\n", office.seconds(), why_no_address(before, client));
      patience = seconds(600);
    }

    char text[48] = {};
    io::format(client.current_lease().address, text);
    std::printf("%6.0f s: the address is %s\n", office.seconds(), text);

    if (!co_await wait_for_address(client, office.loop, seconds(4000), false)) {
      stop.request_cancel(); // enough for this program; yours goes on
      co_return;
    }
    std::printf("%6.0f s: the address is gone\n", office.seconds());
  }
}
// guide: end

// What goes wrong, and when it is put right.
vtr::task<void> nothing(small_office6&, vtr::buffer_pool&) { co_return; }

vtr::task<void> router_is_silent(small_office6& office, vtr::buffer_pool&) {
  office.managed = false;
  co_await office.loop.sleep_for(vtr::time::seconds(100));
  office.router_says(true, false);
}

vtr::task<void> only_names(small_office6& office, vtr::buffer_pool&) {
  office.managed = false;
  office.other = true;
  co_await office.loop.sleep_for(vtr::time::seconds(100));
  office.router_says(true, true);
}

template <manner Bad>
vtr::task<void> server_is_bad(small_office6& office, vtr::buffer_pool&) {
  office.server.now = Bad;
  co_await office.loop.sleep_for(vtr::time::seconds(100));
  office.server.now = manner::honest;
}

vtr::task<void> address_is_taken(small_office6& office, vtr::buffer_pool&) {
  const auto address = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 0x50);
  (void)office.net.add_host(50).net.set_ipv6_address(address, 64, vtr::time::instant::max(),
                                                     vtr::time::instant::max()); // typed in by hand
  co_return;
}

vtr::task<void> buffers_are_taken(small_office6& office, vtr::buffer_pool& buffers) {
  std::array<vtr::lease, 4> others;
  for (vtr::lease& each : others)
    each = buffers.try_acquire();
  co_await office.loop.sleep_for(vtr::time::seconds(100));
}

vtr::task<void> server_dies(small_office6& office, vtr::buffer_pool&) {
  office.server.valid_seconds = 3600;
  co_await office.loop.sleep_for(vtr::time::seconds(60));
  office.server.now = manner::silent;
  co_await office.loop.sleep_for(vtr::time::seconds(4000));
  office.server.now = manner::honest;
}

using trouble = vtr::task<void> (*)(small_office6&, vtr::buffer_pool&);

vtr::task<void> machine_life(small_office6& office, trouble happens) {
  auto socket = vtr::net::legacy::udp6_bind(office.machine, dhcp6::client_port);
  if (!socket)
    co_return;
  vtr::fixed_buffer_pool<2048, 4> buffers; // no more than four, so that they can run out
  vtr::net::dhcp6_host_adapter host(office.machine);
  dhcp6::client client(*socket, office.loop, host, office.machine.mac(), buffers,
                       {.seed = vtr::random::key{1, 2}});
  vtr::net::report_router_flags(office.machine, client);

  io::cancel_source stop;
  // The trouble comes first in the list, so that it is there when the client begins.
  co_await vtr::when_all(happens(office, buffers), client.run(stop.token()),
                         report(client, office, stop));
  office.machine.set_router_flags_hook(nullptr, nullptr);
}

bool run(const char* what, trouble happens) {
  std::printf("%s\n", what);
  small_office6 office;
  return office.run(machine_life(office, happens));
}

} // namespace

int main() {
  bool ran = run("an honest server", nothing);
  ran &= run("a router that does not speak of DHCPv6", router_is_silent);
  ran &= run("a router that speaks of the name servers alone", only_names);
  ran &= run("a silent server", server_is_bad<manner::silent>);
  ran &= run("a server without addresses", server_is_bad<manner::has_none>);
  ran &= run("a server that stops after its offer", server_is_bad<manner::stops_short>);
  ran &= run("an address in use already", address_is_taken);
  ran &= run("no buffer free on this machine", buffers_are_taken);
  ran &= run("a server that dies after a minute, for 4000 s", server_dies);
  return ran ? 0 : 1;
}
