// What callers pay for in pools: a transmit frame's life (acquire with headroom, fill the
// payload, prepend the headers, hand the lease on, release), a lease moved through the
// layers that pass it along, and asking an exhausted pool.
#include <cstring>
#include <utility>
#include <vtr/bench/bench.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace {
[[gnu::noinline]] vtr::lease pass_on(vtr::lease l) noexcept { return l; }
} // namespace

BENCHMARK("pools: acquire, fill 1460 B, prepend 54 B of headers, release", n) {
  static vtr::fixed_buffer_pool<2048, 64> pool;
  static std::byte payload[1460]{};
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::lease l = pool.try_acquire(64);
    std::memcpy(l.append(sizeof payload).data(), payload, sizeof payload);
    std::memset(l.prepend(54).data(), 0, 54);
    vtr::bench::do_not_optimize(l.bytes().data());
  }
}

BENCHMARK("pools: acquire, move through 4 layers, release", n) {
  static vtr::fixed_buffer_pool<2048, 64> pool;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::lease l = pass_on(pass_on(pass_on(pass_on(pool.try_acquire()))));
    vtr::bench::do_not_optimize(l.storage());
  }
}

BENCHMARK("pools: try_acquire on an exhausted pool", n) {
  static vtr::fixed_buffer_pool<2048, 4> pool;
  static vtr::lease held[4] = {pool.try_acquire(), pool.try_acquire(), pool.try_acquire(),
                               pool.try_acquire()};
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::lease l = pool.try_acquire();
    vtr::bench::do_not_optimize(l.empty());
  }
  vtr::bench::do_not_optimize(held);
}

VTR_BENCH_MAIN
