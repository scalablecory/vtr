#include <vtr/bench/bench.hpp>
#include <vtr/time/timer_heap.hpp>

BENCHMARK("time: timer heap insert+pop (1024 live)", n) {
  static vtr::time::fixed_timer_heap<1024> h;
  static vtr::time::timer_node nodes[1024];
  std::uint64_t x = 88172645463325252ull;
  for (std::uint64_t i = 0; i < n; ++i) {
    auto& node = nodes[i % 1024];
    if (node.armed())
      h.erase(node);
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    node.when = vtr::time::instant{static_cast<std::int64_t>(x % 100000)};
    (void)h.insert(node);
  }
  while (h.pop_expired(vtr::time::instant::max())) {
  }
}

VTR_BENCH_MAIN
