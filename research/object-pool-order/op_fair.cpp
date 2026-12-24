// The probe behind phase 12m's item on object_pool: what one object given back and another
// taken cost, in order and in random order, against `new` (glibc) and gheap. Not built by
// the tree.
//
// Every object has a constructor of its own that writes one byte, so that each allocator
// does the same work on the bytes: `acquire()` and `make_unique<T>()` zero an aggregate,
// `make_unique_for_overwrite` does not, and comparing those two measures the zeroing.
//
//   tools/check.py build -p linux-gcc vtr_allocators_hosted
//   tools/probe.py research/object-pool-order/op_fair.cpp --cxx gcc -p linux-gcc
//       --link allocators-hosted
//       --flags="-include $PWD/hal/linux/allocators-hosted/src/system_chunks.cpp"
//
// The same with `clang` for Clang 20. First results (2026-12-24, Ryzen 9 5950X, -O2, GCC 14,
// load about 3, so provisional; ns, best of 9):
//
//   object    alive   goes back   object_pool     new   gheap
//     20 B        1   the same            5.4     9.7    10.6
//     20 B     1000   the oldest          7.7     9.5     8.5
//     20 B     1000   any                17.9     9.8    10.0
//     20 B   100000   any                52.8    27.4    19.6
//    200 B     1000   any                17.1    10.3    10.2
//    200 B   100000   any               139.4    78.2    37.6
//   1500 B        1   the same            5.4    27.1    10.6
//   1500 B     1000   the oldest          9.9    17.5     7.5
//   1500 B     1000   any                17.9    19.5    19.7
//   1500 B   100000   any               120.6    93.7    60.7
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <vector>
#include <vtr/allocators/allocator.hpp>
#include <vtr/gheap/linux.hpp>
#include <vtr/pools/object_pool.hpp>

using heap = vtr::gheap::general_heap;

template <std::size_t N> struct thing {
  char c[N];
  thing() noexcept { c[0] = 1; }
};

struct gheap_delete {
  template <class T> void operator()(T* p) const noexcept {
    heap h;
    vtr::alloc::destroy(h, p);
  }
};

template <class Make> double churn(int live, bool scattered, Make make) {
  std::vector<decltype(make())> v(static_cast<std::size_t>(live));
  for (auto& p : v)
    p = make();
  const long n = 1'000'000;
  double best = 1e30;
  unsigned x = 12345;
  std::size_t at = 0;
  for (int r = 0; r < 9; ++r) {
    const auto t = std::chrono::steady_clock::now();
    for (long i = 0; i < n; ++i) {
      if (scattered) {
        x = x * 1664525u + 1013904223u;
        at = (x >> 8) % static_cast<unsigned>(live);
      } else {
        at = at + 1 == static_cast<std::size_t>(live) ? 0 : at + 1;
      }
      v[at].reset();
      v[at] = make();
    }
    const std::chrono::duration<double, std::nano> d = std::chrono::steady_clock::now() - t;
    best = std::min(best, d.count() / n);
  }
  return best;
}

template <std::size_t N> void row() {
  using T = thing<N>;
  vtr::object_pool<T> pool;
  for (const int live : {1, 1000, 100000})
    for (const bool scattered : {false, true}) {
      if (live == 1 && scattered)
        continue;
      const double p = churn(live, scattered, [&] { return pool.acquire(); });
      const double m = churn(live, scattered, [] { return std::unique_ptr<T>(new T); });
      const double g = churn(live, scattered, [] {
        heap h;
        return std::unique_ptr<T, gheap_delete>(vtr::alloc::create<T>(h));
      });
      std::printf("%5zu B, %6d live, %-9s pool %6.1f  new %6.1f  gheap %6.1f ns\n", N, live,
                  live == 1   ? "same"
                  : scattered ? "scattered"
                              : "in order",
                  p, m, g);
    }
}

int main() {
  row<20>();
  row<64>();
  row<200>();
  row<1500>();
}
