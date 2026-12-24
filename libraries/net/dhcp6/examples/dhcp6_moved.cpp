// A machine that is carried about asks for a new address in each network, whatever the servers
// there say of the old one.
#include "address_watch6.hpp"
#include "small_office6.hpp"

#include <cstdio>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace dhcp6 = vtr::dhcp6;
namespace io = vtr::io;

namespace {

// guide: carried
// The client of a machine that is carried about. Call moved() when the link is back: that ends
// the client with its address, and a new one asks for another.
class carried_client {
public:
  vtr::task<void> run(vtr::net::stack& machine, vtr::exec::executor& loop, vtr::random::key secret,
                      io::cancel_token stop) {
    auto socket = vtr::net::legacy::udp6_bind(machine, dhcp6::client_port);
    if (!socket)
      co_return;
    vtr::paged_buffer_pool<> buffers{2048};
    tidy_host host(machine);
    const forget_at_end end{this};
    while (!stop.requested()) {
      io::linked_cancel_source here(stop);
      here_ = &here.source();
      dhcp6::client client(*socket, loop, host, machine.mac(), buffers, {.seed = secret});
      ++secret.k1; // other numbers for the next one
      vtr::net::report_router_flags(machine, client);
      co_await client.run(here.token());
    }
  }
  void moved() noexcept {
    if (here_ != nullptr)
      here_->request_cancel();
  }

private:
  struct forget_at_end {
    carried_client* self;
    ~forget_at_end() { self->here_ = nullptr; }
  };
  io::cancel_source* here_ = nullptr; // ends the client that runs now
};
// guide: end

void tell(small_office6& office, const char* what) {
  char address[48] = "none";
  for (const auto& slot : office.machine.ipv6_addresses())
    if (slot.usable() && !slot.address.is_link_local())
      address[io::format(slot.address, address)] = '\0';
  std::printf("%4.0f s: %-28s its address: %s\n", office.seconds(), what, address);
}

vtr::task<void> carry(small_office6& office, carried_client& client, io::cancel_source& stop) {
  co_await office.loop.sleep_for(vtr::time::seconds(60));
  tell(office, "the first network");
  office.server.next = 0x77;
  office.server.now = manner::tongue_tied; // it says nothing to the old address
  client.moved();
  co_await office.loop.sleep_for(vtr::time::seconds(1));
  tell(office, "just moved");
  co_await office.loop.sleep_for(vtr::time::seconds(9));
  tell(office, "ten seconds later");
  stop.request_cancel();
}

vtr::task<void> machine_life(small_office6& office) {
  carried_client client;
  io::cancel_source stop;
  co_await vtr::exec::when_all(
      stop, client.run(office.machine, office.loop, vtr::random::key{1, 2}, stop.token()),
      carry(office, client, stop));
  client.moved(); // too late, and harmless
  tell(office, "switched off");
}

} // namespace

int main() {
  small_office6 office;
  return office.run(machine_life(office)) ? 0 : 1;
}
