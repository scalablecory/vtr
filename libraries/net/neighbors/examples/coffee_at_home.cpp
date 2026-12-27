// A coffee machine that is found as coffee.local and asks the grinder beside it for beans, and
// its test: at home, and at the neighbors', whose coffee machine has the name already.
#include <cstdio>
#include <string>
#include <vtr/exec/with_scope.hpp>
#include <vtr/neighbors/machine_name.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/made_up_neighbor.hpp>
#include <vtr/net/testing/made_up_network.hpp>

namespace io = vtr::io;
namespace mdns = vtr::mdns;
namespace net = vtr::net;

// guide: machine
constexpr mdns::service page{.instance = "Coffee machine", .type = "_http._tcp", .port = 80};

// Tells how to reach the machine, and where the grinder is.
vtr::task<void> look_around(auto& name, vtr::exec::open_scope& scope) {
  scope.start(name.run(scope.token())); // the name is there while this runs
  if (const auto mine = co_await name.wait_for_name(scope.token()))
    std::printf("  I am http://%s.local\n", *mine);
  else
    std::printf("  no name: %s\n", describe(name.now().trouble));

  const auto grinder = co_await name.find("grinder.local", scope.token());
  std::printf("  the grinder: %s\n", grinder ? io::text(*grinder).c_str() : "not here");
  scope.cancel(); // says goodbye
}

vtr::task<void> coffee_machine(auto& net) {
  net::machine_name name(net, {.hostname = "coffee"}, page);
  co_await vtr::exec::with_scope(
      [&](vtr::exec::open_scope& scope) { return look_around(name, scope); });
}
// guide: end

// guide: test
using net::testing::made_up_link;

int main() {
  std::printf("at home:\n");
  {
    net::testing::made_up_network home;
    net::testing::made_up_neighbor grinder(home, made_up_link::cable, "grinder");
    net::run(home, [](auto& on) { return coffee_machine(on); });
  }
  std::printf("where somebody has the name:\n");
  {
    net::testing::made_up_network next_door;
    net::testing::made_up_neighbor other(next_door, made_up_link::cable, "coffee");
    net::run(next_door, [](auto& on) { return coffee_machine(on); });
  }
  std::printf("without a cable:\n");
  {
    net::testing::made_up_network nowhere;
    nowhere.leave(made_up_link::cable);
    net::run(nowhere, [](auto& on) { return coffee_machine(on); });
  }
}
// guide: end
