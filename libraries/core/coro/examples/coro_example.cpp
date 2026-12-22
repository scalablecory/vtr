// coro: lazy tasks awaiting each other, the outermost started detached, a task whose
// frame comes from an allocator the caller passes (an arena here) instead of the default
// pool, and two tasks awaited together through when_all.
#include <cstddef>
#include <cstdio>
#include <memory>
#include <vtr/allocators/allocator.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/frame.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>

namespace {
vtr::task<int> square(int x) { co_return x* x; }

// The leading allocator_arg_t and allocator select the frame's storage. The allocator's
// type is a template argument: any allocator of the family (decision 0040).
template <class A>
vtr::task<int> pooled_sum(std::allocator_arg_t, A&, int a, int b) {
  co_return co_await square(a) + co_await square(b);
}

vtr::task<void> store_square(int x, int* out) { *out = co_await square(x); }

// The sum again, its two squares awaited together: when_all runs each child until it
// suspends and resumes this task once both have finished.
template <class A>
vtr::task<void> run(A& frames, int* out) {
  *out = co_await pooled_sum(std::allocator_arg, frames, 3, 4);
  int a = 0;
  int b = 0;
  co_await vtr::when_all(store_square(3, &a), store_square(4, &b));
  out[1] = a + b;
}

// A bump arena over a buffer of the caller's, an allocator of the family whose free does
// nothing: its frames carry no trailer and it is reset as a whole.
struct bump_arena {
  static constexpr bool deallocate_is_noop = true;
  alignas(64) std::byte room[1024];
  std::size_t used = 0;
  void* allocate(std::size_t n, std::size_t align = vtr::alloc::natural) noexcept {
    const std::size_t a = vtr::alloc::resolve_alignment(n, align);
    const std::size_t start = (used + a - 1) & ~(a - 1);
    if (start > sizeof room || n > sizeof room - start)
      return nullptr;
    used = start + n;
    return room + start;
  }
  void deallocate(void*, std::size_t, std::size_t = vtr::alloc::natural) noexcept {}
};
static_assert(vtr::alloc::allocator<bump_arena>);
} // namespace

int main() {
  bump_arena frames;
  int results[2] = {};
  vtr::start_detached(run(frames, results)); // runs to completion: nothing suspends
  std::printf("3^2 + 4^2 = %d, by when_all %d (arena bytes used %zu)\n", results[0], results[1],
              frames.used);
  return results[0] == 25 && results[1] == 25 ? 0 : 1;
}
