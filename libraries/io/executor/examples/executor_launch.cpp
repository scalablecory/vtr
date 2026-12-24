// A very small rocket. The countdown runs while the tank fills, both on one thread.
#include "this_machine.hpp"

#include <cstdio>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/event_loop.hpp>

using namespace vtr;

task<void> count_down(exec::executor& ex) {
  for (const int left : {3, 2, 1}) {
    std::printf("%d\n", left);
    co_await ex.sleep_for(time::milliseconds(200));
  }
}

task<void> fill_tank(exec::executor& ex) {
  co_await ex.sleep_for(time::milliseconds(100)); // the valve opens
  for (const int percent : {30, 60, 100}) {
    std::printf("    the tank is at %d %%\n", percent);
    co_await ex.sleep_for(time::milliseconds(200));
  }
}

task<void> launch(exec::executor& ex) {
  co_await when_all(count_down(ex), fill_tank(ex));
  std::puts("lift-off");
}

int main() {
  this_machine machine;
  exec::executor ex{time::clock_ref(machine)};
  exec::run(ex, launch(ex), machine);
}
