// What becomes of an address that the machine has, when the server, the cable or a neighbor
// makes trouble. Each case runs in a network of its own.
#include "small_office.hpp"

#include <cstdio>
#include <vtr/coro/when_all.hpp>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace dhcp = vtr::dhcp;
namespace io = vtr::io;

namespace {

// Tells of each change, but not of a renewal.
class telling_host : public vtr::net::dhcp_host_adapter {
public:
  explicit telling_host(small_office& office)
      : dhcp_host_adapter(office.machine), office_(&office) {}
  void bind(const dhcp::lease_info& lease) noexcept {
    dhcp_host_adapter::bind(lease);
    if (lease.address == last_)
      return;
    last_ = lease.address;
    char address[16] = {};
    io::format(lease.address, address);
    std::printf("%6.0f s: %s\n", office_->seconds(), address);
  }
  void unbind() noexcept {
    dhcp_host_adapter::unbind();
    last_ = {};
    std::printf("%6.0f s: no address\n", office_->seconds());
  }

private:
  small_office* office_;
  io::ipv4_address last_{};
};

using client_type = dhcp::client<vtr::net::legacy::udp_socket, vtr::exec::executor, telling_host>;

void tell(small_office& office, const char* what) {
  std::printf("%6.0f s: (%s)\n", office.seconds(), what);
}

vtr::task<void> server_dies(small_office& office, client_type&) {
  office.server.now = manner::silent;
  tell(office, "the server dies");
  co_await office.loop.sleep_for(vtr::time::seconds(3000));
  office.server.now = manner::honest;
  tell(office, "it is back, in time");
  co_await office.loop.sleep_for(vtr::time::seconds(3000));
  office.server.now = manner::silent;
  tell(office, "it dies for good");
  co_await office.loop.sleep_for(vtr::time::seconds(4000));
}

vtr::task<void> server_refuses(small_office& office, client_type&) {
  ++office.server.next.value;
  office.server.now = manner::refuses;
  tell(office, "the server wants the address back");
  while (office.server.requests < 2) // the first one was for the address that we have
    co_await office.loop.sleep_for(vtr::time::milliseconds(1));
  office.server.now = manner::honest;
  co_await office.loop.sleep_for(vtr::time::seconds(60));
}

vtr::task<void> neighbor_takes_it(small_office& office, client_type&) {
  ++office.server.next.value;
  tell(office, "a neighbor is given the same address by hand");
  office.net.add_host(50).net.configure({vtr::net::testing::addr(50), 24, {}}); // and announces it
  co_await office.loop.sleep_for(vtr::time::seconds(60));
}

vtr::task<void> cable_is_pulled(small_office& office, client_type& client) {
  client.link_changed(false);
  tell(office, "the cable is out");
  co_await office.loop.sleep_for(vtr::time::seconds(60));
  client.link_changed(true);
  tell(office, "it is in again, on the same network");
  co_await office.loop.sleep_for(vtr::time::seconds(60));
  ++office.server.next.value;
  office.server.now = manner::refuses; // the server of another network says no to our address
  client.link_changed(true);
  tell(office, "it is in another network's socket");
  while (office.server.requests < 3)
    co_await office.loop.sleep_for(vtr::time::milliseconds(1));
  office.server.now = manner::honest;
  co_await office.loop.sleep_for(vtr::time::seconds(60));
}

vtr::task<void> machine_moves(small_office& office, client_type& client) {
  ++office.server.next.value;
  office.server.now = manner::forgetful; // it does not answer who had an address elsewhere
  client.link_changed(true);
  tell(office, "it is in the socket of a network whose server does not know it");
  co_await office.loop.sleep_for(vtr::time::seconds(600));
  char address[16] = {};
  io::format(office.machine.interface().address, address);
  std::printf("%6.0f s: still %s, which is of no use here\n", office.seconds(), address);
  // guide: anew
  client.set_mac(office.machine.mac()); // forget the address, and ask for one as a new machine
  // guide: end
  tell(office, "it asks anew");
  co_await office.loop.sleep_for(vtr::time::seconds(60));
}

using story = vtr::task<void> (*)(small_office&, client_type&);

// Once the machine has had an address for a minute.
vtr::task<void> tell_story(small_office& office, client_type& client, story happens,
                           io::cancel_source& stop) {
  co_await office.loop.sleep_for(vtr::time::seconds(60));
  co_await happens(office, client);
  tell(office, "the machine is switched off");
  stop.request_cancel();
}

vtr::task<void> machine_life(small_office& office, story happens) {
  auto socket = vtr::net::legacy::udp_bind(office.machine, dhcp::client_port);
  if (!socket)
    co_return;
  vtr::paged_buffer_pool<> buffers{2048};
  telling_host host(office);
  client_type client(*socket, office.loop, host, office.machine.mac(), buffers,
                     {.seed = vtr::random::key{1, 2}});
  vtr::net::report_address_loss(office.machine, client);
  io::cancel_source stop;
  co_await vtr::when_all(client.run(stop.token()), tell_story(office, client, happens, stop));
  office.machine.set_address_lost_hook(nullptr, nullptr);
}

bool run(const char* what, story happens) {
  std::printf("%s\n", what);
  small_office office;
  return office.run(machine_life(office, happens));
}

} // namespace

int main() {
  bool ran = run("the server", server_dies);
  ran &= run("the server refuses to renew", server_refuses);
  ran &= run("a neighbor", neighbor_takes_it);
  ran &= run("the cable", cable_is_pulled);
  ran &= run("the machine is carried away", machine_moves);
  return ran ? 0 : 1;
}
