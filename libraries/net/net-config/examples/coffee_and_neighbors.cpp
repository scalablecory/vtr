// A coffee machine that gives itself a name, finds the grinder and follows the printers, and
// its test.
#include <cstdio>
#include <vtr/exec/when_all.hpp>
#include <vtr/net_config/machine_name.hpp>
#include <vtr/net_config/service_browser.hpp>
#include <vtr/net_config/testing/office.hpp>

namespace io = vtr::io;
namespace mdns = vtr::mdns;
namespace net = vtr::net;

// guide: machine
constexpr mdns::service web_page{.instance = "Coffee machine", .type = "_http._tcp", .port = 80};

// Where the grinder is, from whoever answers first.
vtr::task<void> find_grinder(auto& names, io::cancel_token stop) {
  const auto grinder = co_await names.find("grinder.local", vtr::time::seconds(3), stop);
  std::printf("the grinder: %s\n", grinder ? io::text(*grinder).c_str() : "not here");
}

// Tells of each service that comes, moves or goes, until `stop`.
vtr::task<void> follow(net::service_browser& services, io::cancel_token stop) {
  while (const auto news = co_await services.next(stop))
    std::printf("%s: %s, %s:%u\n", describe(news->what), news->name,
                io::text(news->address).c_str(), news->port);
}

vtr::task<void> machine_life(net::stack& machine, vtr::exec::executor& loop,
                             vtr::random::key secret, io::cancel_token stop) {
  net::machine_name names(machine, loop, {.seed = secret, .hostname = "coffee"}, web_page);
  net::service_browser printers(names, "_ipp._tcp");
  net::service_browser shops(names, "_beans._tcp"); // as many as there are types to follow
  io::linked_cancel_source all(stop);
  co_await vtr::exec::when_all(all.source(), names.run(all.token()), printers.run(all.token()),
                               shops.run(all.token()), find_grinder(names, all.token()),
                               follow(printers, all.token()), follow(shops, all.token()));
}
// guide: end

// guide: test
int main() {
  net::testing::office office;
  office.give_addresses(); // this test is not about them
  auto& grinder = office.add_neighbor("grinder");
  auto& printer =
      office.add_neighbor("printer", {.instance = "Laser", .type = "_ipp._tcp", .port = 631});
  office.add_neighbor("roaster", {.instance = "Küche", .type = "_beans._tcp", .port = 7000});
  io::cancel_source stop;
  office.loop.spawn(
      machine_life(office.machine, office.loop, vtr::random::key{1, 2}, stop.token()));
  office.run_for(vtr::time::seconds(5));
  std::printf("a laptop finds coffee.local: %s\n",
              office.laptop_finds("coffee.local") ? "yes" : "no");
  printer.switch_off(); // says goodbye
  office.run_for(vtr::time::seconds(5));
  printer.switch_on();
  office.run_for(vtr::time::seconds(5));
  printer.pull_plug(); // says nothing: its address is good for two minutes
  office.run_for(vtr::time::seconds(150));
  grinder.switch_off();
  stop.request_cancel();
  return office.run_to_the_end() ? 0 : 1;
}
// guide: end
