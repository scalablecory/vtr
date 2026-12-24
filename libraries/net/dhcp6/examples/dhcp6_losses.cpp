// What becomes of an address that the machine has, when the server, the router or the cable makes
// trouble. Each case runs in a network of its own.
#include "address_watch6.hpp"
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

using client_type =
    dhcp6::client<vtr::net::legacy::udp6_socket, vtr::exec::executor, vtr::net::dhcp6_host_adapter>;

void tell(small_office6& office, const char* what) {
  std::printf("%6.0f s: (%s)\n", office.seconds(), what);
}

// Tells of each address that comes or goes, for `duration`.
vtr::task<void> watch(small_office6& office, const client_type& client, int duration) {
  const vtr::time::instant end = office.loop.now() + vtr::time::seconds(duration);
  bool had = has_address(client);
  while (co_await wait_for_address(client, office.loop, end - office.loop.now(), {}, !had)) {
    had = !had;
    char address[48] = "no address";
    if (had)
      address[io::format(client.current_lease().address, address)] = '\0';
    std::printf("%6.0f s: %s\n", office.seconds(), address);
  }
}

vtr::task<void> server_dies(small_office6& office, client_type& client) {
  office.server.now = manner::silent;
  tell(office, "the server dies");
  co_await watch(office, client, 10'000);
  office.server.now = manner::honest;
  tell(office, "it is back, in time");
  co_await watch(office, client, 10'000);
  office.server.now = manner::silent;
  tell(office, "it dies again");
  co_await watch(office, client, 28'800);
  office.server.now = manner::honest;
  tell(office, "it is back, eight hours later");
  co_await watch(office, client, 10'000);
}

vtr::task<void> server_withdraws(small_office6& office, client_type& client) {
  ++office.server.next;
  office.server.now = manner::withdraws;
  tell(office, "the server wants the address back");
  co_await watch(office, client, 5000);
}

vtr::task<void> router_changes(small_office6& office, client_type& client) {
  office.router_says(false, false);
  tell(office, "the router does not speak of DHCPv6 any more");
  co_await watch(office, client, 10'000);
}

vtr::task<void> cable_is_pulled(small_office6& office, client_type& client) {
  client.link_changed(false);
  tell(office, "the cable is out");
  co_await watch(office, client, 60);
  client.link_changed(true);
  tell(office, "it is in again, on the same network");
  co_await watch(office, client, 60);
  ++office.server.next;
  office.server.now = manner::elsewhere;
  client.link_changed(true);
  tell(office, "it is in another network's socket");
  co_await watch(office, client, 60);
}

vtr::task<void> machine_moves(small_office6& office, client_type& client) {
  ++office.server.next;
  office.server.now = manner::tongue_tied;
  client.link_changed(true);
  tell(office, "it is in the socket of a network whose server says nothing to its address");
  co_await watch(office, client, 600);
  if (has_address(client))
    tell(office, "it still has the old address, which is of no use here");
  // guide: anew
  client.start_over(); // forget the address, and ask for one as a new machine
  // guide: end
  tell(office, "it asks anew");
  co_await watch(office, client, 60);
}

using story = vtr::task<void> (*)(small_office6&, client_type&);

vtr::task<void> tell_story(small_office6& office, client_type& client, story happens,
                           io::cancel_source& stop) {
  co_await watch(office, client, 60); // the address comes
  co_await happens(office, client);
  tell(office, "the machine is switched off");
  stop.request_cancel();
}

vtr::task<void> machine_life(small_office6& office, story happens) {
  auto socket = vtr::net::legacy::udp6_bind(office.machine, dhcp6::client_port);
  if (!socket)
    co_return;
  vtr::paged_buffer_pool<> buffers{2048};
  vtr::net::dhcp6_host_adapter host(office.machine);
  client_type client(*socket, office.loop, host, office.machine.mac(), buffers,
                     {.seed = vtr::random::key{1, 2}});
  vtr::net::report_router_flags(office.machine, client);
  io::cancel_source stop;
  co_await vtr::when_all(client.run(stop.token()), tell_story(office, client, happens, stop));
  office.machine.set_router_flags_hook(nullptr, nullptr);
}

bool run(const char* what, story happens) {
  std::printf("%s\n", what);
  small_office6 office;
  return office.run(machine_life(office, happens));
}

} // namespace

int main() {
  bool ran = run("the server", server_dies);
  ran &= run("the server takes the address back", server_withdraws);
  ran &= run("the router", router_changes);
  ran &= run("the cable", cable_is_pulled);
  ran &= run("the machine is carried away", machine_moves);
  return ran ? 0 : 1;
}
