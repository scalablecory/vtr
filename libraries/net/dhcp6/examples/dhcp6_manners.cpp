// Waits for an address, and says why there is none, as dhcp6_watch.cpp does: once for each way in
// which a network can withhold one. The networks exist only in this program.
#include "address_watch6.hpp"
#include "small_office6.hpp"

#include <array>
#include <cstdio>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace dhcp6 = vtr::dhcp6;
namespace io = vtr::io;

namespace {

// Ends the program, long after the last trouble.
vtr::task<void> switch_off(small_office6& office, io::cancel_source& stop) {
  (void)co_await office.loop.sleep_for(vtr::time::seconds(16'000), stop.token());
  stop.request_cancel();
}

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

vtr::task<void> server_is_empty_and_dies(small_office6& office, vtr::buffer_pool&) {
  office.server.now = manner::has_none;
  co_await office.loop.sleep_for(vtr::time::seconds(100));
  office.server.now = manner::silent;
  co_await office.loop.sleep_for(vtr::time::seconds(5000));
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
  tidy_host host(office.machine);
  dhcp6::client client(*socket, office.loop, host, office.machine.mac(), buffers,
                       {.seed = vtr::random::key{1, 2}});
  vtr::net::report_router_flags(office.machine, client);

  io::cancel_source stop;
  // The trouble comes first in the list, so that it is there when the client begins.
  co_await vtr::exec::when_all(stop, happens(office, buffers), client.run(stop.token()),
                               report(client, office.loop, stop.token()), switch_off(office, stop));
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
  ran &=
      run("a server without addresses, and after 100 s silent for 5000", server_is_empty_and_dies);
  return ran ? 0 : 1;
}
