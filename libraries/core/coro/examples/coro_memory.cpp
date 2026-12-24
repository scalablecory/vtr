// An order whose coroutines live in slots of the program's own: the slots bound what they
// take, and too little room is a failure that the program hears of.
#include "event_loop.hpp"

#include <cstddef>
#include <cstdio>
#include <memory>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>

namespace {

// guide: slots
// Room for so many frames at once, each of up to `Bytes` bytes.
template <std::size_t Slots, std::size_t Bytes>
class frame_slots {
public:
  void* allocate(std::size_t bytes, std::size_t) noexcept {
    for (slot& one : slots_)
      if (!one.taken && bytes <= Bytes) {
        one.taken = true;
        return one.room;
      }
    return nullptr;
  }
  void deallocate(void* frame, std::size_t, std::size_t) noexcept {
    for (slot& one : slots_)
      if (one.room == frame)
        one.taken = false;
  }

private:
  struct slot {
    alignas(64) std::byte room[Bytes];
    bool taken = false;
  };
  slot slots_[Slots];
};
static_assert(vtr::alloc::allocator<frame_slots<2, 512>>);
// guide: end

// guide: order
vtr::task<int> price(std::allocator_arg_t, auto&, event_loop& loop, int cents) {
  co_return co_await question{loop, 10, cents};
}

vtr::task<void> order(std::allocator_arg_t, auto& frames, event_loop& loop) {
  int total = 0;
  try {
    for (const int cents : {1299, 450, 2000})
      total += co_await price(std::allocator_arg, frames, loop, cents);
    std::printf("%d ms: %d.%02d euros\n", loop.now, total / 100, total % 100);
  } catch (const vtr::out_of_space& e) { // no room for the frame of a price
    std::printf("the order is off: %s\n", e.what());
  }
}

void run_order(auto& frames) {
  event_loop loop;
  try {
    if (!vtr::start_detached(order(std::allocator_arg, frames, loop)))
      std::puts("the default pool has no memory");
    loop.run();
  } catch (const vtr::out_of_space& e) { // no room for the frame of the order itself
    std::printf("no order: %s\n", e.what());
  }
}
// guide: end

} // namespace

int main() {
  const auto before = vtr::alloc::default_pool::stats().allocations;
  // guide: main
  frame_slots<2, 512> enough; // one for the order, one for the price that it waits for
  run_order(enough);

  frame_slots<2, 64> cramped;
  run_order(cramped);
  // guide: end
  std::printf(
      "allocations outside the slots: %llu\n",
      static_cast<unsigned long long>(vtr::alloc::default_pool::stats().allocations - before));
}
