// A task that computes for a long time without letting the others in, and one that does.
#include <cstdio>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/this_machine.hpp>

using namespace vtr;

namespace {

void compute(time::duration how_long) { // stands in for real work
  const time::system_clock clock;
  const time::instant end = clock.now() + how_long;
  while (clock.now() < end) {
  }
}

// guide: courses
task<void> selfish_course(exec::executor&, bool& done) {
  for (int step = 0; step < 20; ++step)
    compute(10_ms);
  done = true;
  co_return;
}

task<void> polite_course(exec::executor& ex, bool& done) {
  for (int step = 0; step < 20; ++step) {
    compute(10_ms);
    co_await ex.yield(); // first the others, the clock and the sockets
  }
  done = true;
}
// guide: end

task<int> read_gauge(exec::executor& ex, const bool& done) {
  int readings = 0;
  while (!done) {
    ++readings;
    co_await ex.sleep_for(1_ms);
  }
  co_return readings;
}

task<void> fly(exec::executor& ex, const char* name, task<void> (*course)(exec::executor&, bool&)) {
  bool done = false;
  const auto [readings, flown] = co_await when_all(read_gauge(ex, done), course(ex, done));
  std::printf("%s: the gauge was read %s\n", name, readings > 5 ? "all the time" : "once");
}

// guide: main
task<void> two_flights(exec::executor& ex) {
  ex.set_stall_threshold(150_ms); // count each step that takes longer
  co_await ex.yield();            // the first step is not counted
  co_await fly(ex, "selfish", selfish_course);
  co_await fly(ex, "polite", polite_course);
  std::printf("steps over 150 ms: %s\n", ex.stats().stalls > 0 ? "yes" : "no");
}
// guide: end

} // namespace

int main() { exec::run(two_flights); }
