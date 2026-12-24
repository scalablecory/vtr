// Waits for an address, and says why there is none: once for each way in which a network can
// withhold one.
#include "address_watch.hpp"
#include "small_office.hpp"

#include <array>
#include <cstdio>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace dhcp = vtr::dhcp;
namespace io = vtr::io;

namespace {

// guide: report
// Tells of each address that comes or goes, and without one, why: after 15 s, and then every
// 90 s. The client pauses for up to 65 s between two attempts, so each 90 s hold one.
template <class Client>
vtr::task<void> report(const Client& client, address_watch& address, vtr::exec::executor& loop,
                       io::cancel_token stop) {
  const auto say = [&loop](const char* what, const char* which = "") {
    std::printf("%6.0f s: %s%s\n", static_cast<double>(loop.now().ns) * 1e-9, what, which);
  };
  while (!stop.requested()) {
    dhcp::client_stats before = client.stats();
    vtr::time::duration patience = vtr::time::seconds(15);
    while (!co_await address.wait_for_address(patience, stop)) {
      if (stop.requested())
        co_return;
      say(why_no_address(before, client));
      before = client.stats();
      patience = vtr::time::seconds(90);
    }
    char text[16] = {};
    io::format(client.lease().address, text);
    say("the address is ", text);

    if (co_await address.wait_for_loss(stop))
      say("the address is gone");
  }
}
// guide: end

// Ends the program, long after the last trouble.
vtr::task<void> switch_off(small_office& office, io::cancel_source& stop) {
  (void)co_await office.loop.sleep_for(vtr::time::seconds(5000), stop.token());
  stop.request_cancel();
}

// What goes wrong, and when it is put right.
vtr::task<void> nothing(small_office&, vtr::buffer_pool&) { co_return; }

template <manner Bad>
vtr::task<void> server_is_bad(small_office& office, vtr::buffer_pool&) {
  office.server.now = Bad;
  co_await office.loop.sleep_for(vtr::time::seconds(110));
  office.server.now = manner::honest;
}

vtr::task<void> server_refuses_and_dies(small_office& office, vtr::buffer_pool&) {
  office.server.now = manner::refuses;
  co_await office.loop.sleep_for(vtr::time::seconds(50));
  office.server.now = manner::silent;
  co_await office.loop.sleep_for(vtr::time::seconds(200));
  office.server.now = manner::honest;
}

vtr::task<void> addresses_are_taken(small_office& office, vtr::buffer_pool&) {
  office.net.add_host(50); // somebody typed these in by hand
  office.net.add_host(51);
  co_return;
}

vtr::task<void> buffers_are_taken(small_office& office, vtr::buffer_pool& buffers) {
  std::array<vtr::lease, 4> others;
  for (vtr::lease& each : others)
    each = buffers.try_acquire();
  co_await office.loop.sleep_for(vtr::time::seconds(110));
}

vtr::task<void> loans_are_short(small_office& office, vtr::buffer_pool&) {
  office.server.lease_seconds = 3;
  co_await office.loop.sleep_for(vtr::time::seconds(110));
  office.server.lease_seconds = 3600;
}

vtr::task<void> server_dies(small_office& office, vtr::buffer_pool&) {
  co_await office.loop.sleep_for(vtr::time::seconds(60));
  office.server.now = manner::silent;
  co_await office.loop.sleep_for(vtr::time::seconds(3600));
  office.server.now = manner::honest;
}

using trouble = vtr::task<void> (*)(small_office&, vtr::buffer_pool&);

vtr::task<void> machine_life(small_office& office, trouble happens) {
  auto socket = vtr::net::legacy::udp_bind(office.machine, dhcp::client_port);
  if (!socket)
    co_return;
  vtr::fixed_buffer_pool<2048, 4> buffers; // no more than four, so that they can run out
  address_watch address(office.machine, office.loop);
  dhcp::client client(*socket, office.loop, address, office.machine.mac(), buffers,
                      {.seed = vtr::random::key{1, 2}});
  vtr::net::report_address_loss(office.machine, client);

  io::cancel_source stop;
  // The trouble comes first in the list, so that it is there when the client begins.
  co_await vtr::exec::when_all(stop, happens(office, buffers), client.run(stop.token()),
                               report(client, address, office.loop, stop.token()),
                               switch_off(office, stop));
}

bool run(const char* what, trouble happens) {
  std::printf("%s\n", what);
  small_office office;
  return office.run(machine_life(office, happens));
}

} // namespace

int main() {
  bool ran = run("an honest server", nothing);
  ran &= run("a silent server", server_is_bad<manner::silent>);
  ran &= run("a server that refuses", server_is_bad<manner::refuses>);
  ran &= run("a server that refuses, and after 50 s is silent", server_refuses_and_dies);
  ran &= run("a server that offers the broadcast address", server_is_bad<manner::offers_wrong>);
  ran &= run("a server that stops after its offer", server_is_bad<manner::stops_short>);
  ran &= run("a server that lends for three seconds", loans_are_short);
  ran &= run("two addresses in use already", addresses_are_taken);
  ran &= run("no buffer free on this machine", buffers_are_taken);
  ran &= run("a server that dies after a minute, for an hour", server_dies);
  return ran ? 0 : 1;
}
