// What a thousand waiting tasks take, and what it costs to wake them.
#include <cstdio>
#include <vtr/allocators/pool.hpp>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;
using vtr::testing::counting_frames;

namespace {

unsigned long long allocations() {
  return static_cast<unsigned long long>(alloc::default_pool::stats().allocations);
}

// guide: tasks
task<void> blink(std::allocator_arg_t, counting_frames&, exec::executor& ex, int times) {
  for (int i = 0; i < times; ++i)
    co_await ex.sleep_for(time::seconds(1));
}

task<void> thousand_lamps(exec::executor& ex) {
  counting_frames frames; // counts, and passes each request on to the default pool
  exec::task_scope lamps(ex);
  const auto before = allocations();
  for (int i = 0; i < 1000; ++i) // without memory, the program ends here
    if (!lamps.spawn(blink(std::allocator_arg, frames, ex, 100)))
      std::puts("no memory for a lamp");
  const auto started = allocations();
  co_await lamps.join();
  std::printf("to start 1000 tasks:   %llu allocations, %zu bytes for each task\n",
              started - before, frames.largest);
  std::printf("to wake them 100 times: %llu allocations\n", allocations() - started);
}
// guide: end

} // namespace

int main() {
  sim::world world;
  sim::virtual_clock clock(world);
  exec::executor ex{time::clock_ref(clock)};
  exec::run(ex, thousand_lamps(ex), world);
  std::printf("the executor itself:   %zu bytes\n", sizeof ex);
}
