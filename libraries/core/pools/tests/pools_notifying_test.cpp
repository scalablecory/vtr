// Selected release policies preserve fixed and paged ownership and observe bypass
// acquisitions through the ordinary base reference on the source's owning core.
#include <vtr/pools/notifying_buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

namespace {
struct publication {
  unsigned* count;
  vtr::buffer_pool** source;
  bool* restored;
  void operator()() const noexcept {
    ++*count;
    *restored = (*source)->available() == (*source)->count() && (*source)->stats().live_bytes == 0;
  }
};
} // namespace

TEST_CASE("notifying pools: fixed release restores accounting before publication") {
  unsigned count = 0;
  vtr::buffer_pool* observed = nullptr;
  bool restored = false;
  vtr::notifying_fixed_buffer_pool<64, 1, publication> pool(
      publication{&count, &observed, &restored});
  observed = &pool;
  vtr::buffer_pool& erased = pool;
  auto held = erased.try_acquire(8);
  REQUIRE(held);
  CHECK_EQ(held.headroom(), 8u);
  CHECK(!erased.try_acquire());
  held.reset();
  CHECK_EQ(count, 1u);
  CHECK(restored);
  CHECK_EQ(pool.available(), 1u);
  CHECK_EQ(pool.stats().live_bytes, 0u);
  auto next = pool.try_acquire();
  REQUIRE(next);
  next.reset();
  CHECK_EQ(count, 2u);
}

TEST_CASE("notifying pools: paged release delegates slab ownership and external recovery") {
  unsigned count = 0;
  vtr::buffer_pool* observed = nullptr;
  bool restored = false;
  vtr::notifying_paged_buffer_pool<publication> pool(128,
                                                     publication{&count, &observed, &restored});
  observed = &pool;
  vtr::buffer_pool& erased = pool;
  auto held = erased.try_acquire();
  REQUIRE(held);
  CHECK(pool.owns(held.storage()));
  held.reset();
  CHECK_EQ(count, 1u);
  CHECK(restored);
  CHECK_EQ(pool.stats().live_bytes, 0u);
  CHECK_EQ(pool.available(), pool.count());
  pool.notify_recovery();
  CHECK_EQ(count, 2u);
}
