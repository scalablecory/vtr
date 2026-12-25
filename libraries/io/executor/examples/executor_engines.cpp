// Every engine is tried before the launch. One that fails stops the trial of the others.
#include <cstdio>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/exec/launch.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/exec/with_scope.hpp>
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
    if (!co_await ex.sleep_for(1_s, stop)) {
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
task<void> monday(exec::executor& ex) {
  try {
    co_await exec::when_all([&](auto stop) { return try_engine(ex, {1}, stop); },
                            [&](auto stop) { return try_engine(ex, {2, 4}, stop); },
                            [&](auto stop) { return try_engine(ex, {3}, stop); });
    std::puts("monday: ready");
  } catch (const failure& e) { // each has ended by now
    std::printf("monday: no launch: %s\n", e.what());
  }
}
// guide: end

// guide: any
task<void> tuesday(exec::executor& ex, const std::vector<engine>& engines) {
  co_await exec::with_scope([&](exec::open_scope& trial) {
    for (const engine& each : engines)
      trial.start(try_engine(ex, each, trial.token()));
  });
  std::puts("tuesday: ready");
}
// guide: end

task<void> two_days(exec::executor& ex) {
  co_await monday(ex);
  const std::vector<engine> sound{{1}, {2}, {3}, {4}};
  co_await tuesday(ex, sound);
}

} // namespace

int main() {
  sim::world world;
  exec::run(world, two_days);
}
