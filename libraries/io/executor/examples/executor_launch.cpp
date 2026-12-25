// A very small rocket. The countdown runs while the tank fills, both on one thread.
#include <cstdio>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/this_machine.hpp>

using namespace vtr;

task<void> count_down(exec::executor& ex) {
  for (const int left : {3, 2, 1}) {
    std::printf("%d\n", left);
    co_await ex.sleep_for(200_ms);
  }
}

task<int> fill_tank(exec::executor& ex) {
  int percent = 0;
  co_await ex.sleep_for(100_ms); // the valve opens
  for (const int more : {30, 30, 38}) {
    percent += more;
    std::printf("    the tank is at %d %%\n", percent);
    co_await ex.sleep_for(200_ms);
  }
  co_return percent;
}

task<void> launch(exec::executor& ex) {
  const auto [counted, percent] = co_await when_all(count_down(ex), fill_tank(ex));
  std::printf("lift-off, with a tank of %d %%\n", percent);
}

int main() { exec::run(launch); }
