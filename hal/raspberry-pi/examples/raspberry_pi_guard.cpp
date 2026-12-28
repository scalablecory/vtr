// A program that hangs one day, on a simulated Raspberry Pi whose watchdog is on.
#include <cstdio>
#include <vtr/coro/task.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/raspberry_pi/computer.hpp>
#include <vtr/raspberry_pi/testing/sim_pi.hpp>
#include <vtr/raspberry_pi/watchdog.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/time/time.hpp>

namespace pi = vtr::raspberry_pi;
using vtr::time::seconds;

namespace {

// guide: guard
// The Pi starts again when the program has not come by here for ten seconds.
vtr::task<void> guard(auto& computer, vtr::io::cancel_token stop) {
  pi::watchdog dog(computer);
  do
    dog.start(seconds(10)); // each call begins again
  while (co_await computer.time().sleep_for(seconds(2), stop));
  dog.stop();
}
// guide: end

using sim_chip = pi::testing::sim_pi<vtr::sim::world>;

// Works for a minute, and then never gives the loop its turn again.
vtr::task<void> work(auto& computer, sim_chip& chip) {
  co_await computer.time().sleep_for(seconds(60));
  std::printf("after a minute the Pi has started again %u times\n", chip.power.resets);
  const auto end = chip.world().now() + seconds(30);
  while (chip.world().now() < end)
    chip.world().wait(end);
  (void)chip.poll();
  std::printf("after 30 seconds in one place: %u\n", chip.power.resets);
}

vtr::task<void> box(auto& computer, sim_chip& chip) {
  vtr::io::cancel_source done; // when the work ends, the watchdog is stopped
  co_await vtr::exec::when_any(done, guard(computer, done.token()), work(computer, chip));
}

} // namespace

int main() {
  vtr::sim::world world;
  sim_chip chip(world);
  sim_chip::computer_type computer(chip);
  computer.run(box(computer, chip));
}
