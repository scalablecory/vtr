// A task that computes for a long time without letting the others in, and one that does.
#include "this_machine.hpp"

#include <cstdio>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/event_loop.hpp>

using namespace vtr;

namespace {

void compute(time::duration how_long) { // stands in for real work
  const this_machine machine;
  const time::instant end = machine.now() + how_long;
  while (machine.now() < end) {
  }
}

// guide: courses
task<void> selfish_course(exec::executor&, bool& done) {
  for (int step = 0; step < 20; ++step)
    compute(time::milliseconds(10));
  done = true;
  co_return;
}

task<void> polite_course(exec::executor& ex, bool& done) {
  for (int step = 0; step < 20; ++step) {
    compute(time::milliseconds(10));
    co_await ex.yield(); // whoever is ready goes first
  }
  done = true;
}
// guide: end

task<void> read_gauge(exec::executor& ex, const bool& done, int& readings) {
  while (!done) {
    ++readings;
    co_await ex.sleep_for(time::milliseconds(1));
  }
}

task<void> fly(exec::executor& ex, const char* name, task<void> (*course)(exec::executor&, bool&)) {
  bool done = false;
  int readings = 0;
  co_await when_all(read_gauge(ex, done, readings), course(ex, done));
  std::printf("%s: the gauge was read %s\n", name, readings > 5 ? "all the time" : "once");
}

task<void> two_flights(exec::executor& ex) {
  co_await ex.yield(); // from here on the executor sees how long each step takes
  co_await fly(ex, "selfish", selfish_course);
  co_await fly(ex, "polite", polite_course);
}

} // namespace

int main() {
  this_machine machine;
  // guide: main
  exec::executor ex{time::clock_ref(machine)};
  ex.set_stall_threshold(time::milliseconds(150)); // count each step that takes longer
  exec::run(ex, exec::loop_config{.ready_budget = 1}, two_flights(ex), machine);
  std::printf("steps over 150 ms: %s\n", ex.stats().stalls > 0 ? "yes" : "no");
  // guide: end
}
