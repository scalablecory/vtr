// What a thousand waiting tasks take, and what it costs to wake them.
#include <cstdio>
#include <vtr/allocators/pool.hpp>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/exec/launch.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/within.hpp>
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
    co_await ex.sleep_for(1_s);
}

task<void> thousand_lamps(exec::executor& ex) {
  counting_frames frames; // counts, and passes each request on to the default pool
  const auto before = allocations();
  unsigned long long started = 0;
  co_await exec::with_scope([&](exec::open_scope& lamps) {
    for (int i = 0; i < 1000; ++i)
      lamps.start(blink(std::allocator_arg, frames, ex, 100));
    started = allocations();
  });
  std::printf("to start 1000 tasks:   %llu allocations, %zu bytes for each task\n",
              started - before, frames.largest);
  std::printf("to wake them 100 times: %llu allocations\n", allocations() - started);
}
// guide: end

task<bool> wait(exec::executor& ex, io::cancel_token stop) {
  co_return bool(co_await ex.sleep_for(1_s, stop));
}

// Counts the frame of each task too.
task<void> calls(exec::executor& ex) {
  const auto nap = [&](auto stop) { return ex.sleep_for(1_s, stop); };
  const auto one = [&](auto stop) { return wait(ex, stop); };
  auto before = allocations();
  (void)co_await io::within(ex, 2_s, nap);
  std::printf("within, of a sleep:    %llu allocations\n", allocations() - before);
  before = allocations();
  (void)co_await io::within(ex, 2_s, one);
  std::printf("within, of a task:     %llu allocations\n", allocations() - before);
  before = allocations();
  (void)co_await exec::when_all(one, one);
  std::printf("when_all, of 2 tasks:  %llu allocations\n", allocations() - before);
  before = allocations();
  (void)co_await exec::when_any(one, one);
  std::printf("when_any, of 2 tasks:  %llu allocations\n", allocations() - before);
}

task<void> measure(exec::executor& ex) {
  co_await thousand_lamps(ex);
  co_await calls(ex);
  std::printf("the executor itself:   %zu bytes\n", sizeof ex);
}

} // namespace

int main() {
  sim::world world;
  exec::run(world, measure);
}
