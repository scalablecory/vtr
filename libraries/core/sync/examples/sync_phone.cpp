// Three people call a doctor who has one telephone. One of them hangs up before it is free.
#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/sync/sync.hpp>

using namespace vtr;

int minutes(const exec::executor& ex) { return static_cast<int>(ex.now().ns / 60'000'000'000); }

// guide: phone
task<void> call(exec::executor& ex, sync::semaphore& line, const char* name,
                io::cancel_token hung_up = {}) {
  const auto connected = co_await line.acquire(hung_up);
  if (!connected) {
    std::printf("%d min: %s hangs up\n", minutes(ex), name);
    co_return;
  }
  std::printf("%d min: %s talks to the doctor\n", minutes(ex), name);
  co_await ex.sleep_for(time::seconds(5 * 60));
  line.release();
}

task<void> consulting_hour(exec::executor& ex) {
  sync::semaphore line(ex, 1);
  io::cancel_source grace_gives_up;
  exec::task_scope callers(ex);
  callers.spawn(call(ex, line, "Ada"));
  callers.spawn(call(ex, line, "Grace", grace_gives_up.token()));
  callers.spawn(call(ex, line, "Linus"));
  co_await ex.sleep_for(time::seconds(2 * 60));
  grace_gives_up.request_cancel();
  co_await callers.join();
}
// guide: end

int main() {
  sim::world world;
  sim::virtual_clock clock(world);
  exec::executor ex{time::clock_ref(clock)};
  exec::run(ex, consulting_hour(ex), world);
}
