// A test of a program's coroutines: refuses each of their frames in turn, and checks that
// every refusal was heard of and that none left a frame behind.
#include "event_loop.hpp"

#include <cstdio>
#include <memory>
#include <vtr/coro/start.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/testing/counting_frames.hpp>

namespace {

vtr::task<int> price(std::allocator_arg_t, auto& frames [[maybe_unused]], event_loop& loop,
                     int cents) {
  co_return co_await ask(loop, 10, cents);
}

// guide: order
vtr::task<void> order(std::allocator_arg_t, auto& frames, event_loop& loop, int& total) {
  try {
    for (const int cents : {1299, 450, 2000})
      total += co_await price(std::allocator_arg, frames, loop, cents);
  } catch (const vtr::out_of_space&) {
    total = -1; // no order rather than half of one
  }
}
// guide: end

// guide: refuse
// Runs an order with frame number `nth` refused. Whether there was such a frame.
bool refuse(std::size_t nth, int& unheard, int& left) {
  event_loop loop;
  vtr::testing::counting_frames frames{.refuse_after = nth, .refusals = 1};
  int total = 0;
  try {
    vtr::start(std::allocator_arg, frames, order(std::allocator_arg, frames, loop, total));
    loop.run();
  } catch (const vtr::out_of_space&) {
    total = -1; // the order's own frame, or the one that starts it
  }
  unheard += frames.refused != 0 && total != -1;
  left += frames.in_use() != 0;
  return frames.refused != 0;
}
// guide: end

} // namespace

int main() {
  int unheard = 0, left = 0;
  std::size_t frames = 0;
  while (frames < 100 && refuse(frames, unheard, left))
    ++frames;
  std::printf("every frame refused once: %s\n", frames > 0 && frames < 100 ? "yes" : "no");
  std::printf("refusals not heard of: %d\n", unheard);
  std::printf("runs that left a frame behind: %d\n", left);
}
