// A valve that has five seconds to open, and a launch that waits for one of two answers.
#include "valve.hpp"

#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;

namespace {

int seconds(const exec::executor& ex) { return static_cast<int>(ex.now().ns / 1'000'000'000); }

// guide: race
// Stands in for a radio: `heard` when somebody has spoken, and not when `stop` ended it.
task<void> listen(exec::executor& ex, int after, bool& heard, io::cancel_token stop) {
  if (co_await ex.sleep_for(time::seconds(after), stop))
    heard = true;
}

task<bool> may_launch(exec::executor& ex, int ground_after, int crew_after) {
  bool go = false, hold = false;
  io::cancel_source over;
  co_await exec::when_any(over, listen(ex, ground_after, go, over.token()),
                          listen(ex, crew_after, hold, over.token()));
  co_return go && !hold;
}
// guide: end

task<void> morning(exec::executor& ex) {
  // guide: morning
  for (const int turns : {3, 60}) {
    const bool open = co_await open_in_time(ex, turns);
    std::printf("%2d s: %s\n", seconds(ex), open ? "the valve is open" : "the valve is stuck");
  }
  for (const int crew_after : {90, 2}) {
    const bool go = co_await may_launch(ex, 4, crew_after);
    std::printf("%2d s: %s\n", seconds(ex), go ? "ground says go" : "the crew says hold");
  }
  // guide: end
}

} // namespace

int main() {
  sim::world world; // a clock that jumps to what comes next
  sim::virtual_clock clock(world);
  exec::executor ex{time::clock_ref(clock)};
  exec::run(ex, morning(ex), world);
}
