// Every engine is tried before the launch. One that fails stops the trial of the others.
#include <cstdio>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;

namespace {

struct engine {
  int number;
  int fails_after = 0; // seconds; 0 for a sound one
};

int seconds(const exec::executor& ex) { return static_cast<int>(ex.now().ns / 1'000'000'000); }

// guide: engine
task<void> try_engine(exec::executor& ex, engine tried, io::cancel_token stop) {
  for (int second = 1; second <= 10; ++second) {
    if (!co_await ex.sleep_for(time::seconds(1), stop)) {
      std::printf("%2d s: engine %d shut down\n", seconds(ex), tried.number);
      co_return;
    }
    if (second == tried.fails_after)
      raise<io_failure>(errc::io_failure);
  }
  std::printf("%2d s: engine %d is fine\n", seconds(ex), tried.number);
}
// guide: end

// guide: three
task<bool> try_three(exec::executor& ex, engine left, engine middle, engine right) {
  io::cancel_source shut_down;
  try {
    co_await exec::when_all(shut_down, try_engine(ex, left, shut_down.token()),
                            try_engine(ex, middle, shut_down.token()),
                            try_engine(ex, right, shut_down.token()));
  } catch (const failure& e) { // each has ended by now
    std::printf("%2d s: no launch: %s\n", seconds(ex), e.what());
    co_return false;
  }
  co_return true;
}
// guide: end

// guide: any
task<bool> try_all(exec::executor& ex, const std::vector<engine>& engines) {
  exec::task_scope trial(ex);
  bool started = true;
  try {
    for (const engine& each : engines)
      started = trial.spawn(try_engine(ex, each, trial.token())) && started;
  } catch (...) { // no memory for one more
    started = false;
  }
  if (!started)
    trial.cancel();
  try {
    co_await trial.join(); // until each has ended, however it ended
  } catch (const failure& e) {
    std::printf("%2d s: no launch: %s\n", seconds(ex), e.what());
    co_return false;
  }
  co_return started;
}
// guide: end

task<void> two_days(exec::executor& ex) {
  const bool monday = co_await try_three(ex, {1}, {2, 4}, {3});
  const std::vector<engine> sound{{1}, {2}, {3}, {4}};
  const bool tuesday = co_await try_all(ex, sound);
  if (!monday && tuesday)
    std::printf("%2d s: ready\n", seconds(ex));
}

} // namespace

int main() {
  sim::world world;
  sim::virtual_clock clock(world);
  exec::executor ex{time::clock_ref(clock)};
  exec::run(ex, two_days(ex), world);
}
