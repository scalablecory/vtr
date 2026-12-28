// The kitchen timer without a keyboard, and three hours in no time.
#include "kitchen.hpp"

#include <vtr/exec/launch.hpp>
#include <vtr/sim/doorbell.hpp>
#include <vtr/sim/world.hpp>

// guide: test
task<void> a_cook_types(exec::executor& clock, orders::sender out) {
  (void)out.try_send(dish{"roast", 3 * 60 * 60});
  co_await clock.sleep_for(2_h);
  (void)out.try_send(dish{"potatoes", 30 * 60});
} // `out` ends: no more will come

task<void> evening(exec::executor& clock, sim::world& world) {
  orders typed(clock, world);
  clock.spawn(a_cook_types(clock, typed.make_sender()));
  co_await kitchen(clock, typed);
  std::printf("after %d minutes\n", static_cast<int>(clock.now().ns / 60'000'000'000));
}

int main() {
  sim::world world;
  exec::run(world, [&](exec::executor& clock) { return evening(clock, world); });
}
// guide: end
