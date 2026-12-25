// What coroutines cost: the bytes of a frame and the number of allocations, counted for the
// product page and for coroutines that differ in where they keep a buffer.
#include "event_loop.hpp"

#include <cstddef>
#include <cstdio>
#include <memory>
#include <vtr/allocators/pool.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/coro/when_all.hpp>

using vtr::testing::counting_frames;

namespace {

vtr::task<int> price(event_loop& loop) { co_return co_await question{loop, 30, 1299}; }
vtr::task<int> stock(event_loop& loop) { co_return co_await question{loop, 20, 4}; }

// guide: coroutines
// A leading std::allocator_arg and an allocator say where a coroutine's frame comes from.
vtr::task<void> one_question(std::allocator_arg_t, counting_frames&, event_loop& loop) {
  co_await question{loop, 10, 0};
}

vtr::task<void> product_page(std::allocator_arg_t, counting_frames&, event_loop& loop) {
  const auto [cents, pieces] = co_await vtr::when_all(price(loop), stock(loop));
  co_await question{loop, 15, pieces > 0 ? 2 : 14};
}

vtr::task<void> buffer_inside(std::allocator_arg_t, counting_frames&, event_loop& loop) {
  char text[4096];
  std::snprintf(text, sizeof text, "%d days", co_await question{loop, 10, 2});
  co_await question{loop, 10, text[0]};
}

vtr::task<void> buffer_scoped(std::allocator_arg_t, counting_frames&, event_loop& loop) {
  const int days = co_await question{loop, 10, 2};
  int first = 0;
  {
    char text[4096]; // gone before the next wait
    std::snprintf(text, sizeof text, "%d days", days);
    first = text[0];
  }
  co_await question{loop, 10, first};
}

int first_letter(int days) {
  char text[4096];
  std::snprintf(text, sizeof text, "%d days", days);
  return text[0];
}
vtr::task<void> buffer_outside(std::allocator_arg_t, counting_frames&, event_loop& loop) {
  const int days = co_await question{loop, 10, 2};
  co_await question{loop, 10, first_letter(days)};
}
// guide: end

// guide: measure
// Runs a coroutine to its end and prints what it took.
void measure(const char* name, auto coroutine) {
  event_loop loop;
  counting_frames frames; // passes each request on to the default pool
  const auto before = vtr::alloc::default_pool::stats().allocations;
  const bool started = vtr::start_detached(coroutine(std::allocator_arg, frames, loop));
  loop.run();
  const auto taken = vtr::alloc::default_pool::stats().allocations - before;
  std::printf("%-15s %5zu bytes, %llu allocations%s\n", name, frames.largest,
              static_cast<unsigned long long>(taken), started ? "" : " (not started)");
}
// guide: end

} // namespace

int main() {
  measure("one_question", one_question);
  measure("product_page", product_page);
  measure("buffer_inside", buffer_inside);
  measure("buffer_scoped", buffer_scoped);
  measure("buffer_outside", buffer_outside);
}
