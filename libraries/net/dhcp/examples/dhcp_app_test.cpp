// Tests a program's own behavior on a network without a DHCP server, and on one whose server
// comes late, without either.
#include "address_watch.hpp"
#include "small_office.hpp"

#include <cstdio>
#include <string>
#include <vtr/coro/when_all.hpp>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace dhcp = vtr::dhcp;
namespace io = vtr::io;

namespace {

// guide: code
// The code under test: a coffee machine, whose display tells how to reach it. It makes coffee
// without a network too, so it does not wait for one for more than ten seconds.
struct coffee_machine {
  std::string display = "starting";

  vtr::task<void> run(vtr::net::stack& machine, vtr::exec::executor& loop, vtr::random::key secret,
                      io::cancel_token stop) {
    auto socket = vtr::net::legacy::udp_bind(machine, dhcp::client_port);
    if (!socket)
      co_return;
    vtr::paged_buffer_pool<> buffers{2048};
    address_watch address(machine, loop);
    dhcp::client client(*socket, loop, address, machine.mac(), buffers, {.seed = secret});
    vtr::net::report_address_loss(machine, client);
    io::linked_cancel_source both(stop); // or when one of the two ends by an exception
    co_await vtr::exec::when_all(both.source(), client.run(both.token()),
                                 show(client, address, both.token()));
  }

private:
  template <class Client>
  vtr::task<void> show(const Client& client, address_watch& address, io::cancel_token stop) {
    while (!stop.requested()) {
      if (co_await address.wait_for_address(vtr::time::seconds(10), stop)) {
        char text[16] = {};
        io::format(client.lease().address, text);
        display = std::string("http://") + text;
        (void)co_await address.wait_for_loss(stop);
      }
      display = "coffee only"; // at once, for nobody answers at the old address
    }
  }
};
// guide: end

// guide: test
// What the display says after each of these many seconds, with a server of this manner that
// becomes an honest one after a minute.
vtr::task<void> look(small_office& office, coffee_machine& machine, io::cancel_source& stop) {
  for (const int seconds : {1, 11, 48, 60}) {
    co_await office.loop.sleep_for(vtr::time::seconds(seconds));
    std::printf("%6.0f s: %s\n", office.seconds(), machine.display.c_str());
    if (office.seconds() >= 60)
      office.server.now = manner::honest;
  }
  stop.request_cancel();
}

vtr::task<void> both(small_office& office, coffee_machine& machine, io::cancel_source& stop) {
  co_await vtr::when_all(
      machine.run(office.machine, office.loop, vtr::random::key{1, 2}, stop.token()),
      look(office, machine, stop));
}

bool test(const char* what, manner of_the_server) {
  std::printf("%s\n", what);
  small_office office;
  office.server.now = of_the_server;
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
  ran &= test("a server that is silent at first:", manner::silent);
  ran &= test("a server that refuses at first:", manner::refuses);
  // guide: end
  return ran ? 0 : 1;
}
