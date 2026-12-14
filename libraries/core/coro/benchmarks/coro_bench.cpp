#include <vtr/allocators/single_instance.hpp>
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>

namespace {
vtr::task<int> leaf(int x) { co_return x + 1; }
vtr::task<void> loop(std::uint64_t n, int* out) {
  int v = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    v = co_await leaf(v);
  *out = v;
}
template <class A>
vtr::task<int> pooled_leaf(std::allocator_arg_t, A&, int x) {
  co_return x + 1;
}
template <class A>
vtr::task<void> pooled_loop(A& r, std::uint64_t n, int* out) {
  int v = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    v = co_await pooled_leaf(std::allocator_arg, r, v);
  *out = v;
}
// A child called in a loop with its frame from a single-instance pool (the pattern
// decision 0040 adds).
vtr::task<void> cached_loop(std::uint64_t n, int* out) {
  vtr::alloc::single_instance_pool<> cache;
  co_await pooled_loop(cache, n, out);
}

// The coroutine-chain measurement (decision 0096 item 5): a chain of eight awaits whose
// leaf returns, or throws a value caught at the top. `fail` is read through a volatile so
// the compiler keeps both paths in every frame.
struct chain_failure {
  int depth;
};
volatile bool chain_fails = false;
vtr::task<int> chain(int depth) {
  if (depth == 0) {
    if (chain_fails)
      throw chain_failure{depth};
    co_return 1;
  }
  const int below = co_await chain(depth - 1);
  co_return below + 1;
}
vtr::task<void> chain_loop(std::uint64_t n, int* out) {
  int v = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    try {
      v += co_await chain(8);
    } catch (const chain_failure& e) {
      v += e.depth;
    }
  }
  *out = v;
}
} // namespace

BENCHMARK("coro: chain of 8 awaits, the leaf returns", n) {
  chain_fails = false;
  int out = 0;
  vtr::start_detached(chain_loop(n, &out));
  vtr::bench::do_not_optimize(out);
}

BENCHMARK("coro: chain of 8 awaits, the leaf throws, caught at the top", n) {
  chain_fails = true;
  int out = 0;
  vtr::start_detached(chain_loop(n, &out));
  vtr::bench::do_not_optimize(out);
  chain_fails = false;
}

BENCHMARK("coro: create+await+destroy child task (default pool frame)", n) {
  int out = 0;
  vtr::start_detached(loop(n, &out));
  vtr::bench::do_not_optimize(out);
}

BENCHMARK("coro: create+await+destroy child task (fixed pool)", n) {
  static vtr::fixed_frame_pool<128, 4> pool;
  int out = 0;
  vtr::start_detached(pooled_loop(pool, n, &out));
  vtr::bench::do_not_optimize(out);
}

BENCHMARK("coro: create+await+destroy child task (single-instance pool)", n) {
  int out = 0;
  vtr::start_detached(cached_loop(n, &out));
  vtr::bench::do_not_optimize(out);
}

VTR_BENCH_MAIN
