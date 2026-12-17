// coro: lazy tasks awaiting each other, the outermost started detached, and a task whose
// frame comes from an allocator the caller passes (an arena here) instead of the default
// pool.
#include <cstddef>
#include <cstdio>
#include <memory>
#include <vtr/allocators/allocator.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/frame.hpp>
#include <vtr/coro/task.hpp>

namespace {
vtr::task<int> square(int x) { co_return x* x; }

// The leading allocator_arg_t and allocator select the frame's storage. The allocator's
// type is a template argument: any allocator of the family (decision 0040).
template <class A>
vtr::task<int> pooled_sum(std::allocator_arg_t, A&, int a, int b) {
  co_return co_await square(a) + co_await square(b);
}

template <class A>
vtr::task<void> run(A& frames, int* out) {
  *out = co_await pooled_sum(std::allocator_arg, frames, 3, 4);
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
  int result = 0;
  vtr::start_detached(run(frames, &result)); // runs to completion: nothing suspends
  std::printf("3^2 + 4^2 = %d (arena bytes used %zu)\n", result, frames.used);
  return result == 25 ? 0 : 1;
}
