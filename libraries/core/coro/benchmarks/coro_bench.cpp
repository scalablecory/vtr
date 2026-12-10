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
vtr::task<int> pooled_leaf(std::allocator_arg_t, vtr::frame_resource&, int x) { co_return x + 1; }
vtr::task<void> pooled_loop(vtr::frame_resource& r, std::uint64_t n, int* out) {
  int v = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    v = co_await pooled_leaf(std::allocator_arg, r, v);
  *out = v;
}
// A child called in a loop with its frame from a single-instance pool (the pattern
// decision 0040 adds), through the type-erased handle.
vtr::task<int> any_leaf(vtr::use_frames, int x) { co_return x + 1; }
vtr::task<void> cached_loop(std::uint64_t n, int* out) {
  vtr::alloc::single_instance_pool<> cache;
  int v = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    v = co_await any_leaf(cache, v);
  *out = v;
}
} // namespace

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
