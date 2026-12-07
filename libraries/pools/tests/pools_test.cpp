#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/object_pool.hpp>
#include <vtr/testing/testing.hpp>

TEST_CASE("pools: buffer pool exhaustion, reuse and accounting") {
  vtr::fixed_buffer_pool<100, 3> pool;
  CHECK_EQ(pool.stats().reserved_bytes, 300u);
  auto a = pool.try_acquire();
  auto b = pool.try_acquire(16);
  auto c = pool.try_acquire();
  CHECK(a && b && c);
  CHECK_EQ(b.headroom(), 16u);
  CHECK_EQ(a.capacity(), 100u);
  CHECK_EQ(reinterpret_cast<std::uintptr_t>(a.storage()) % 64, 0u);
  auto d = pool.try_acquire();
  CHECK(!d);
  CHECK_EQ(pool.stats().acquire_failures, 1u);
  CHECK_EQ(pool.stats().live_bytes, 300u);
  CHECK_EQ(pool.stats().cached_bytes, 0u);
  std::byte* storage = b.storage();
  b.reset();
  CHECK_EQ(pool.available(), 1u);
  auto e = pool.try_acquire();
  CHECK(e.storage() == storage); // LIFO reuse keeps caches warm
  CHECK_EQ(e.headroom(), 0u);
  CHECK_EQ(pool.stats().high_water_live, 300u);
}

TEST_CASE("pools: leases move without double release") {
  vtr::fixed_buffer_pool<64, 1> pool;
  vtr::lease x = pool.try_acquire();
  vtr::lease y = std::move(x);
  CHECK(x.empty()); // NOLINT(bugprone-use-after-move): moved-from state is specified
  CHECK(!y.empty());
  y = vtr::lease{};
  CHECK_EQ(pool.available(), 1u);
}

namespace {
struct widget {
  int* counter;
  explicit widget(int* c) : counter(c) { ++*counter; }
  ~widget() { --*counter; }
};
} // namespace

TEST_CASE("pools: object pool bounded with handles") {
  int alive = 0;
  vtr::object_pool<widget, 2> pool;
  {
    auto a = pool.acquire(&alive);
    auto b = pool.acquire(&alive);
    auto c = pool.acquire(&alive);
    CHECK(a && b && !c);
    CHECK_EQ(alive, 2);
    CHECK_EQ(pool.live(), 2u);
  }
  CHECK_EQ(alive, 0);
  CHECK_EQ(pool.live(), 0u);
  widget* raw = pool.create(&alive);
  REQUIRE(raw);
  pool.destroy(raw);
  CHECK_EQ(alive, 0);
}
