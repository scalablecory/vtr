// Tests the valve's five seconds, in no time.
#include "valve.hpp"

#include <cstdio>
#include <vtr/exec/launch.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;

namespace {

constexpr time::duration never = 1_h;

// guide: test
struct valve_case {
  const char* name;
  int turns;
  time::duration stop_after;
  bool opens;
  time::duration takes;
};

void check(const valve_case& c) {
  sim::world world;
  io::cancel_source stop;
  world.after(c.stop_after, [&] { stop.request_cancel(); });

  const bool open =
      exec::run(world, [&](exec::executor& ex) { return open_in_time(ex, c.turns, stop.token()); });
  const bool right = open == c.opens && world.now() == time::instant{} + c.takes;
  std::printf("%-22s %s\n", c.name, right ? "ok" : "WRONG");
}
// guide: end

} // namespace

int main() {
  // guide: cases
  check({"opens in four turns", 4, never, true, 4_s});
  check({"needs six turns", 6, never, false, 5_s}); // five would end with the limit: a toss-up
  check({"stopped after two", 3, 2_s, false, 2_s});
  // guide: end
}
