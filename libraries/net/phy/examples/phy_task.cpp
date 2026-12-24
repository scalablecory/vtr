// Follows a link in a task, so that the program does other things meanwhile.
#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/phy/link_follower.hpp>
#include <vtr/phy/testing/sim_mdio.hpp>
#include <vtr/sim/world.hpp>

namespace phy = vtr::phy;
using vtr::exec::executor;

long long seconds(const executor& ex) { return ex.now().since_epoch().count_ms() / 1000; }

// guide: task
vtr::task<void> watch(executor& ex, phy::mdio_bus auto& bus, vtr::io::cancel_token stop) {
  phy::link_follower port(phy::c22_phy(bus, 3));
  while (!stop.requested()) {
    if (const auto link = port.poll(ex.now()))
      std::printf("%2lld s  the link is %s\n", seconds(ex), link->up ? "up" : "down");
    (void)co_await ex.sleep_until(port.next_deadline(), stop);
  }
}
// guide: end

vtr::task<void> day(executor& ex, phy::testing::sim_mdio& bus) {
  vtr::io::cancel_source evening;
  if (!ex.spawn(watch(ex, bus, evening.token()), "watch"))
    std::puts("no memory for the watch");
  co_await ex.sleep_for(vtr::time::seconds(3));
  std::printf("%2lld s  the program does something else\n", seconds(ex));
  bus.set_cable(3, false);
  co_await ex.sleep_for(vtr::time::seconds(2));
  evening.request_cancel();
  co_await ex.sleep_for(vtr::time::seconds(1)); // the watch ends
}

int main() {
  phy::testing::sim_mdio bus;
  bus.add_c22(3);
  vtr::sim::world world; // time that jumps to the next thing that happens
  vtr::sim::virtual_clock clock(world);
  executor ex{vtr::time::clock_ref(clock)};
  vtr::exec::run(ex, day(ex, bus), world);
}
