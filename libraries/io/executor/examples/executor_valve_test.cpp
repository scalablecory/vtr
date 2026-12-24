// Tests the valve's five seconds, in no time.
#include "valve.hpp"

#include <cstdio>
#include <vtr/exec/run.hpp>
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

void check(const valve_case& c) {
  sim::world world;
  sim::virtual_clock clock(world);
  io::cancel_source stop;
  exec::executor ex{time::clock_ref(clock)};
  world.after(time::seconds(c.stop_after), [&] { stop.request_cancel(); });

  const bool open = exec::run(ex, open_in_time(ex, c.turns, stop.token()), world);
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
