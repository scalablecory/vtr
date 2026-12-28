// What callers pay for in pools: a transmit frame's life (acquire with headroom, fill the
// payload, prepend the headers, hand the lease on, release), a lease moved through the
// layers that pass it along, and asking an exhausted pool; a bare acquire and release on a
// fixed and on a paged pool, a paged pool's growth and give-back, and an object pool's
// acquire and release, also with many objects alive that go back in any order, beside `new`.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/object_pool.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace {
[[gnu::noinline]] vtr::lease pass_on(vtr::lease lent) noexcept { return lent; }

struct particle {
  char bytes[20];
  particle() noexcept { bytes[0] = 1; } // one byte, whoever allocates
};

// Gives any one of Alive objects back and makes another, n times. The objects are made once
// and stay between the runs of a benchmark, so that their places are mixed.
template <std::size_t Alive, class Make>
void churn(std::uint64_t n, Make make) {
  static auto held = [&] {
    std::vector<decltype(make())> all;
    all.reserve(Alive);
    for (std::size_t i = 0; i < Alive; ++i)
      all.push_back(make());
    return all;
  }();
  static std::uint32_t x = 12345;
  for (std::uint64_t i = 0; i < n; ++i) {
    x = x * 1664525u + 1013904223u;
    auto& one = held[(x >> 8) % Alive];
    one.reset();
    one = make();
  }
}
} // namespace

BENCHMARK("pools: acquire, fill 1460 B, prepend 54 B of headers, release", n) {
  static vtr::fixed_buffer_pool<2048, 64> pool;
  static std::byte payload[1460]{};
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::lease lent = pool.try_acquire(64);
    std::memcpy(lent.append(sizeof payload).data(), payload, sizeof payload);
    std::memset(lent.prepend(54).data(), 0, 54);
    vtr::bench::do_not_optimize(lent.bytes().data());
  }
}

BENCHMARK("pools: acquire, move through 4 layers, release", n) {
  static vtr::fixed_buffer_pool<2048, 64> pool;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::lease lent = pass_on(pass_on(pass_on(pass_on(pool.try_acquire()))));
    vtr::bench::do_not_optimize(lent.storage());
  }
}

BENCHMARK("pools: acquire and release, fixed_buffer_pool", n) {
  static vtr::fixed_buffer_pool<2048, 64> pool;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::lease lent = pool.try_acquire();
    vtr::bench::do_not_optimize(lent.storage());
  }
}

// The fast path: the current slab has room (its first acquire took the slab).
BENCHMARK("pools: acquire and release, paged_buffer_pool", n) {
  static vtr::paged_buffer_pool<> pool(2048);
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::lease lent = pool.try_acquire();
    vtr::bench::do_not_optimize(lent.storage());
  }
}

// The slow path: a slab's worth and one more taken (a second slab from the page heap),
// then all released (the first slab given back).
BENCHMARK("pools: paged_buffer_pool takes a slab and gives one back", n) {
  static vtr::paged_buffer_pool<> pool(2048);
  static std::vector<vtr::lease> held;
  for (std::uint64_t i = 0; i < n; ++i) {
    for (std::uint32_t k = 0; k <= pool.buffers_per_slab(); ++k)
      held.push_back(pool.try_acquire());
    held.clear();
  }
  vtr::bench::do_not_optimize(pool.slabs().given_back);
}

// An object built in a slot and destroyed with its handle; the current slab has room.
BENCHMARK("pools: object_pool acquire and release", n) {
  struct session {
    std::uint64_t id;
    std::uint64_t bytes;
  };
  static vtr::object_pool<session> pool;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::pool_ptr<session> held = pool.acquire(i, std::uint64_t{0});
    vtr::bench::do_not_optimize(held.get());
  }
}

// One of Alive objects goes back, any of them, and another is made: from the pool and from the
// heap, which construct the same object.
BENCHMARK("pools: object_pool, any of 1000 goes back", n) {
  static vtr::object_pool<particle> pool;
  churn<1000>(n, [] { return pool.acquire(); });
}
BENCHMARK("pools: new, any of 1000 goes back", n) {
  churn<1000>(n, [] { return std::make_unique<particle>(); });
}
BENCHMARK("pools: object_pool, any of 100,000 goes back", n) {
  static vtr::object_pool<particle> pool;
  churn<100'000>(n, [] { return pool.acquire(); });
}
BENCHMARK("pools: new, any of 100,000 goes back", n) {
  churn<100'000>(n, [] { return std::make_unique<particle>(); });
}

BENCHMARK("pools: try_acquire on an exhausted pool", n) {
  static vtr::fixed_buffer_pool<2048, 4> pool;
  static vtr::lease held[4] = {pool.try_acquire(), pool.try_acquire(), pool.try_acquire(),
                               pool.try_acquire()};
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::lease lent = pool.try_acquire();
    vtr::bench::do_not_optimize(lent.empty());
  }
  vtr::bench::do_not_optimize(held);
}

VTR_BENCH_MAIN
