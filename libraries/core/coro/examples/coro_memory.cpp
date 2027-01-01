// An order whose coroutines live in memory of the program's own.
#include "event_loop.hpp"

#include <cstdio>
#include <vtr/allocators/pool.hpp>
#include <vtr/coro/fixed_frames.hpp>
#include <vtr/coro/start.hpp>
#include <vtr/coro/task.hpp>

namespace {

// guide: order
template <class Frames>
struct shop {
  event_loop& loop;
  Frames frames = {};
  Frames& coroutine_frame_allocator() noexcept { return frames; } // for all of them below

  vtr::task<int> price(int cents) { co_return co_await ask(loop, 10, cents); }

  vtr::task<void> order() {
    int total = 0;
    for (const int cents : {1299, 450, 2000})
      total += co_await price(cents);
    std::printf("%d ms: %d.%02d euros\n", loop.now, total / 100, total % 100);
  }
};
// guide: end

} // namespace

int main() {
  const auto before = vtr::alloc::default_pool::stats().allocations;
  event_loop loop;
  // guide: main
  shop<vtr::fixed_frames<3, 512>> corner{loop}; // the start, the order, and the price it waits for
  vtr::start(corner, corner.order());
  loop.run();
  // guide: end
  std::printf("every frame fits in 512 bytes: %s\n", corner.frames.largest() <= 512 ? "yes" : "no");
  std::printf(
      "allocations outside: %llu\n",
      static_cast<unsigned long long>(vtr::alloc::default_pool::stats().allocations - before));
}
