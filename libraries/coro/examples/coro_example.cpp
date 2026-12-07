// coro: lazy tasks awaiting each other, the outermost started detached, and a task whose
// frame comes from a fixed pool instead of the heap (the freestanding way).
#include <cstdio>
#include <memory>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/frame.hpp>
#include <vtr/coro/task.hpp>

namespace {
vtr::task<int> square(int x) { co_return x* x; }

// The leading allocator_arg_t and frame_resource& select the frame's storage.
vtr::task<int> pooled_sum(std::allocator_arg_t, vtr::frame_resource&, int a, int b) {
  co_return co_await square(a) + co_await square(b);
}

vtr::task<void> run(vtr::frame_resource& pool, int* out) {
  *out = co_await pooled_sum(std::allocator_arg, pool, 3, 4);
}
} // namespace

int main() {
  vtr::fixed_frame_pool<512, 4> pool;
  int result = 0;
  vtr::start_detached(run(pool, &result)); // runs to completion: nothing suspends
  std::printf("3^2 + 4^2 = %d (pool frames in use now %zu, at most %zu)\n", result, pool.in_use(),
              pool.high_water());
  return result == 25 && pool.in_use() == 0 ? 0 : 1;
}
