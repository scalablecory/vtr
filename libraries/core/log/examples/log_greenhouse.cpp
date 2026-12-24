// The greenhouse does its work in tasks, and one more task writes the log beside them.
#include "greenhouse.hpp"

#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/log/drain.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;
using event_log = log::logger<settings, log::sinks<console>>;

// guide: tasks
task<void> heat(exec::executor& ex, event_log& events) {
  for (const double degrees : {7.5, 5.5, 4.5}) {
    check_temperature(events, degrees);
    co_await ex.sleep_for(time::seconds(60));
  }
}

task<void> water(exec::executor& ex, event_log& events) {
  co_await ex.sleep_for(time::seconds(90));
  events.info<door, "opened">(); // left out by the settings
  events.info<watering, "bed {bed} watered with {litres} l">(3, 1.5);
}

task<void> night(exec::executor& ex, event_log& events) {
  exec::task_scope writer(ex);
  writer.spawn(log::drain(events, ex, writer.token()));

  exec::task_scope work(ex);
  work.spawn(heat(ex, events));
  work.spawn(water(ex, events));
  co_await work.join();

  events.info<log::cat::app, "good morning">();
  writer.cancel();
  co_await writer.join();
  while (events.drain_some(64) > 0) {
  } // what the writer had not written yet
}
// guide: end

int main() {
  sim::world world;
  sim::virtual_clock clock(world);
  exec::executor ex{time::clock_ref(clock)};
  event_log events(time::clock_ref(clock), log::sinks<console>(console(screen{}, {})));
  exec::run(ex, night(ex, events), world);
}
