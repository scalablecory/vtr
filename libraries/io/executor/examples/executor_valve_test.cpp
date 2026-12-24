// Tests the valve's five seconds, in no time.
#include "valve.hpp"

#include <cstdio>
#include <cstdlib>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;

namespace {

constexpr int never = 1000;

// guide: test
struct valve_case {
  const char* name;
  int turns;
  int stop_after; // seconds
  bool opens;
  int seconds; // how long it takes
};

task<void> keep(task<bool> work, bool& result) { result = co_await std::move(work); }

void check(const valve_case& c) {
  sim::world world;
  sim::virtual_clock clock(world);
  io::cancel_source stop;
  exec::executor ex{time::clock_ref(clock)};
  world.after(time::seconds(c.stop_after), [&] { stop.request_cancel(); });
  world.after(time::seconds(3600), [] { // no test lasts an hour: something never ends
    std::puts("stuck");
    std::exit(1);
  });

  bool open = false;
  exec::run(ex, keep(open_in_time(ex, c.turns, stop.token()), open), world);
  const auto took = world.now() - time::instant{};
  const bool right = open == c.opens && took == time::seconds(c.seconds);
  std::printf("%-22s %s\n", c.name, right ? "ok" : "WRONG");
}
// guide: end

} // namespace

int main() {
  // guide: cases
  check({"opens in four turns", 4, never, true, 4});
  check({"needs one too many", 5, never, false, 5}); // at five seconds sharp, the limit wins
  check({"stopped after two", 3, 2, false, 2});
  // guide: end
}
