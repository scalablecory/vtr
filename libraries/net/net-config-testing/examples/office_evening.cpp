// What a machine meets when its office is not well: a server that is silent until somebody
// starts it, and a neighbor that loses its power.
#include <cstdio>
#include <vtr/net_config/leased_address.hpp>
#include <vtr/net_config/testing/office.hpp>

namespace net = vtr::net;

int main() {
  net::testing::office office;
  office.dhcp.now = net::testing::manner::silent;
  net::leased_address address(office.machine, office.loop, {.seed = vtr::random::key{1, 2}});
  vtr::io::cancel_source stop;
  office.loop.spawn(address.run(stop.token()));

  const auto tell = [&](const char* when) {
    const net::address_state now = address.now();
    std::printf("%s: %s, %s\n", when, vtr::io::text(now.address).c_str(), describe(now.trouble));
  };
  office.run_for(vtr::time::seconds(60)); // takes no time
  tell("the server is silent");
  office.dhcp.now = net::testing::manner::honest;
  office.run_for(vtr::time::seconds(120));
  tell("it is started");

  auto& printer = office.add_neighbor("printer");
  office.run_for(vtr::time::seconds(3));
  std::printf("the printer: %s\n", office.laptop_finds("printer.local") ? "there" : "gone");
  printer.pull_plug();
  std::printf("without power: %s\n", office.laptop_finds("printer.local") ? "there" : "gone");
  stop.request_cancel();
  return office.run_to_the_end() ? 0 : 1;
}
