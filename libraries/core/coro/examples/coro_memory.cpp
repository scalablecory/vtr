// An order whose coroutines live in memory of the program's own: it bounds what they take,
// and too little room is a failure that the program hears of.
#include "event_loop.hpp"

#include <cstdio>
#include <memory>
#include <vtr/allocators/pool.hpp>
#include <vtr/coro/fixed_frames.hpp>
#include <vtr/coro/start.hpp>
#include <vtr/coro/task.hpp>

namespace {

// guide: order
vtr::task<int> price(std::allocator_arg_t, auto&, event_loop& loop, int cents) {
  co_return co_await ask(loop, 10, cents);
}

vtr::task<void> order(std::allocator_arg_t, auto& frames, event_loop& loop) {
  int total = 0;
  for (const int cents : {1299, 450, 2000})
    total += co_await price(std::allocator_arg, frames, loop, cents);
  std::printf("%d ms: %d.%02d euros\n", loop.now, total / 100, total % 100);
}

void run_order(auto& frames) {
  event_loop loop;
  const auto off = [](const std::exception& e) { std::printf("the order is off: %s\n", e.what()); };
  try {
    vtr::start(std::allocator_arg, frames, order(std::allocator_arg, frames, loop), off);
  } catch (const vtr::out_of_space& e) { // no room for the order itself
    off(e);
  }
  loop.run();
}
// guide: end

} // namespace

int main() {
  const auto before = vtr::alloc::default_pool::stats().allocations;
  // guide: main
  vtr::fixed_frames<3, 512> enough; // the start, the order, and the price it waits for
  run_order(enough);

  vtr::fixed_frames<3, 32> cramped;
  run_order(cramped);
  // guide: end
  std::printf("every frame fits in 512 bytes: %s\n", enough.largest() <= 512 ? "yes" : "no");
  std::printf(
      "allocations outside: %llu\n",
      static_cast<unsigned long long>(vtr::alloc::default_pool::stats().allocations - before));
}
