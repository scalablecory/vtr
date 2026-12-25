// Three people call a doctor who has one telephone. One of them hangs up before it is free.
#include <cstdio>
#include <vtr/exec/launch.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/within.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/sync/sync.hpp>

using namespace vtr;

int minutes(const exec::executor& ex) { return static_cast<int>(ex.now().ns / 60'000'000'000); }

// guide: phone
task<void> call(exec::executor& ex, sync::mutex& line, const char* name, time::duration patience) {
  const auto connected =
      co_await io::within(ex, patience, [&](auto hung_up) { return line.lock(hung_up); });
  if (!connected) {
    std::printf("%2d min: %s hangs up\n", minutes(ex), name);
    co_return;
  }
  std::printf("%2d min: %s talks to the doctor\n", minutes(ex), name);
  co_await ex.sleep_for(5_min);
}

task<void> consulting_hour(exec::executor& ex) {
  sync::mutex line(ex);
  co_await exec::with_scope([&](exec::open_scope& callers) {
    callers.start(call(ex, line, "Ada", 10_min));
    callers.start(call(ex, line, "Grace", 2_min));
    callers.start(call(ex, line, "Linus", 10_min));
  });
}
// guide: end

int main() {
  sim::world world;
  exec::run(world, consulting_hour);
}
