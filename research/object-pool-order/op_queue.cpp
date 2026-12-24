// How many objects of 1500 bytes can wait in a queue, the oldest leaving first, before
// object_pool is slower than `new`? The second probe behind phase 12m's item on object_pool,
// built as op_fair.cpp is. Not built by the tree. Results: results-2026-12-24.txt.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <vector>
#include <vtr/allocators/allocator.hpp>
#include <vtr/gheap/linux.hpp>
#include <vtr/pools/object_pool.hpp>

using heap = vtr::gheap::general_heap;

struct thing {
  char c[1500];
  thing() noexcept { c[0] = 1; }
};

struct gheap_delete {
  void operator()(thing* p) const noexcept {
    heap h;
    vtr::alloc::destroy(h, p);
  }
};

// The best time of a pair, and in `same` how many of 100 new objects lie where the one just
// given back was.
template <class Make> double churn(int live, Make make, double& same) {
  std::vector<decltype(make())> v(static_cast<std::size_t>(live));
  for (auto& p : v)
    p = make();
  const long n = 1'000'000;
  double best = 1e30;
  std::size_t at = 0;
  for (int r = 0; r < 5; ++r) {
    const auto t = std::chrono::steady_clock::now();
    for (long i = 0; i < n; ++i) {
      at = at + 1 == static_cast<std::size_t>(live) ? 0 : at + 1;
      v[at].reset();
      v[at] = make();
    }
    const std::chrono::duration<double, std::nano> d = std::chrono::steady_clock::now() - t;
    best = std::min(best, d.count() / n);
  }
  long back = 0;
  for (long i = 0; i < n; ++i) {
    at = at + 1 == static_cast<std::size_t>(live) ? 0 : at + 1;
    const void* was = v[at].get();
    v[at].reset();
    v[at] = make();
    back += v[at].get() == was;
  }
  same = 100.0 * static_cast<double>(back) / n;
  return best;
}

int main() {
  vtr::object_pool<thing> pool;
  std::printf("%u places in a slab\n", pool.slots_per_slab());
  for (const int live : {1000, 3000, 10000, 20000, 30000, 50000, 100000}) {
    double pool_same = 0, new_same = 0, gheap_same = 0;
    const double p = churn(live, [&] { return pool.acquire(); }, pool_same);
    const double m = churn(live, [] { return std::unique_ptr<thing>(new thing); }, new_same);
    const double g = churn(
        live,
        [] {
          heap h;
          return std::unique_ptr<thing, gheap_delete>(vtr::alloc::create<thing>(h));
        },
        gheap_same);
    std::printf("%6d alive (%3d MB): pool %5.1f (%3.0f%% same place)  new %5.1f (%3.0f%%)  "
                "gheap %5.1f (%3.0f%%)\n",
                live, live * 1536 / 1000000, p, pool_same, m, new_same, g, gheap_same);
  }
}
