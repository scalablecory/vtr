// Target program of decision 0244: a coffee machine whose display tells how to reach it, and
// its test in three networks. In no CMakeLists.txt: it does not compile until the calls exist.
#include <cstdio>
#include <string>
#include <vtr/exec/when_all.hpp>
#include <vtr/net_config/leased_address.hpp>
#include <vtr/net_config/testing/office.hpp>

namespace io = vtr::io;
namespace net = vtr::net;
using net::testing::manner;

// guide: machine
// Makes coffee without a network too, so it waits only fifteen seconds before it says so.
struct coffee_machine {
  std::string display = "starting";

  vtr::task<void> run(net::stack& machine, vtr::exec::executor& loop, vtr::random::key secret,
                      io::cancel_token stop) {
    net::leased_address address(machine, loop, {.seed = secret, .hostname = "coffee-machine"});
    io::linked_cancel_source both(stop); // or when one of the two ends by an exception
    co_await vtr::exec::when_all(both.source(), address.run(both.token()),
                                 show(address, both.token()));
  }

private:
  vtr::task<void> show(net::leased_address& address, io::cancel_token stop) {
    auto now = co_await address.wait_for_address(vtr::time::seconds(15), stop);
    io::ipv4_address shown;
    do {
      shown = now.value_or(io::ipv4_address{});
      char text[16] = {};
      io::format(shown, text);
      display = shown.is_any() ? std::string("coffee only: ") + describe(address.last_trouble())
                               : std::string("http://") + text;
      now = co_await address.wait_for_change(shown, stop);
    } while (now);
  }
};
// guide: end

// guide: test
bool test(const char* what, manner of_the_server) {
  net::testing::office office;
  office.dhcp.now = of_the_server;
  coffee_machine coffee;
  io::cancel_source stop;
  office.loop.spawn(coffee.run(office.machine, office.loop, vtr::random::key{1, 2}, stop.token()));
  office.run_for(vtr::time::seconds(20));
  std::printf("%s: %s\n", what, coffee.display.c_str());
  stop.request_cancel();
  return office.run_to_the_end();
}

int main() {
  bool ran = test("a good server", manner::honest);
  ran &= test("no server", manner::silent);
  ran &= test("one that takes its offer back", manner::refuses);
  return ran ? 0 : 1;
}
// guide: end
// Prints:
//   a good server: http://10.0.0.50
//   no server: coffee only: no server answers
//   one that takes its offer back: coffee only: a server refuses the address that it offered
