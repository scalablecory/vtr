// Tests a program's own behavior in networks that give it an address, that let it make its own,
// and that do neither, without any of them.
#include "address_watch6.hpp"
#include "small_office6.hpp"

#include <cstdio>
#include <string>
#include <vtr/coro/when_all.hpp>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace dhcp6 = vtr::dhcp6;
namespace io = vtr::io;

namespace {

// guide: code
// The code under test: a coffee machine, whose display tells how to reach it. It makes coffee
// without a network too, so it does not wait for one for more than ten seconds.
struct coffee_machine {
  std::string display = "starting";

  vtr::task<void> run(vtr::net::stack& machine, vtr::exec::executor& loop, vtr::random::key secret,
                      io::cancel_token stop) {
    auto socket = vtr::net::legacy::udp6_bind(machine, dhcp6::client_port);
    if (!socket)
      co_return;
    vtr::paged_buffer_pool<> buffers{2048};
    tidy_host host(machine);
    dhcp6::client client(*socket, loop, host, machine.mac(), buffers, {.seed = secret});
    vtr::net::report_router_flags(machine, client);
    io::linked_cancel_source both(stop); // or when one of the two ends by an exception
    co_await vtr::exec::when_all(both.source(), client.run(both.token()),
                                 show(machine, loop, both.token()));
  }

private:
  vtr::task<void> show(vtr::net::stack& machine, vtr::exec::executor& loop, io::cancel_token stop) {
    for (int second = 0; !stop.requested(); ++second) {
      std::string found;
      for (const auto& slot : machine.ipv6_addresses()) // from the server, or its own
        if (slot.state == vtr::net::v6::address_state::preferred && !slot.address.is_link_local()) {
          char text[48] = {};
          io::format(slot.address, text);
          found = std::string("http://[") + text + "]";
        }
      if (!found.empty())
        display = found;
      else if (second >= 10)
        display = "coffee only";
      (void)co_await loop.sleep_for(vtr::time::seconds(1), stop);
    }
    display = "coffee only"; // the client gives the address back
  }
};
// guide: end

// guide: test
// What the display says after each of these many seconds, while the server is of this manner
// for the first minute, and then an honest one.
vtr::task<void> look(small_office6& office, coffee_machine& machine, io::cancel_source& stop) {
  for (const int seconds : {1, 11, 48, 90}) {
    co_await office.loop.sleep_for(vtr::time::seconds(seconds));
    std::printf("%6.0f s: %s\n", office.seconds(), machine.display.c_str());
    if (office.seconds() >= 60)
      office.server.now = manner::honest;
  }
  stop.request_cancel();
}

vtr::task<void> both(small_office6& office, coffee_machine& machine, io::cancel_source& stop) {
  co_await vtr::when_all(
      machine.run(office.machine, office.loop, vtr::random::key{1, 2}, stop.token()),
      look(office, machine, stop));
}

bool test(const char* what, manner of_the_server, bool own_addresses = false) {
  std::printf("%s\n", what);
  small_office6 office;
  office.server.now = of_the_server;
  office.managed = !own_addresses;
  office.own_addresses = own_addresses;
  coffee_machine machine;
  io::cancel_source stop;
  const bool ran = office.run(both(office, machine, stop));
  std::printf("   at the end: %s\n", machine.display.c_str());
  return ran;
}
// guide: end

} // namespace

int main() {
  // guide: cases
  bool ran = test("an honest server:", manner::honest);
  ran &= test("a server without addresses at first:", manner::has_none);
  ran &= test("a network whose machines make their own:", manner::honest, true);
  // guide: end
  return ran ? 0 : 1;
}
