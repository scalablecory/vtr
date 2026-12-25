#include <algorithm>
#include <cstddef>
#include <span>
#include <type_traits>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace {
using vtr::testing::panics;
// Ends a panics() child right after the step that should have panicked, so a later failure
// (in a destructor, say) cannot stand in for the one under test.
[[noreturn]] void survived() { vtr::testing::exit_child(0); }
} // namespace

// buffer_pool

TEST_CASE("pools: buffers are aligned to 64 bytes and spaced by the rounded size") {
  vtr::fixed_buffer_pool<100, 3> pool;
  auto a = pool.try_acquire();
  auto b = pool.try_acquire();
  REQUIRE(a && b);
  CHECK_EQ(reinterpret_cast<std::uintptr_t>(a.storage()) % 64, 0u);
  CHECK_EQ(reinterpret_cast<std::uintptr_t>(b.storage()) % 64, 0u);
  const auto gap =
      b.storage() > a.storage() ? b.storage() - a.storage() : a.storage() - b.storage();
  CHECK_EQ(gap, 128);           // 100 rounded up to the alignment
  CHECK_EQ(a.capacity(), 100u); // the capacity is the requested size, not the stride
  CHECK_EQ(pool.buffer_size(), 100u);
  CHECK_EQ(pool.count(), 3u);
}

TEST_CASE("pools: unaligned caller memory of memory_required bytes is enough") {
  constexpr std::uint32_t size = 100, count = 4;
  alignas(64) std::byte memory[vtr::buffer_pool::memory_required(size, count) + 1];
  // Starting one byte past an alignment boundary costs the most padding.
  vtr::buffer_pool pool(std::span(memory + 1, vtr::buffer_pool::memory_required(size, count)), size,
                        count);
  vtr::lease l[count];
  for (auto& x : l) {
    x = pool.try_acquire();
    REQUIRE(x);
    CHECK_EQ(reinterpret_cast<std::uintptr_t>(x.storage()) % 64, 0u);
    CHECK(x.storage() >= memory + 1);
    CHECK(x.storage() + size <= memory + sizeof memory);
    CHECK(pool.owns(x.storage()));
  }
  CHECK_EQ(pool.available(), 0u);
}

TEST_CASE("pools: memory smaller than memory_required panics") {
  CHECK(panics([] {
    alignas(64) std::byte memory[vtr::buffer_pool::memory_required(64, 2) - 1];
    vtr::buffer_pool pool{std::span<std::byte>(memory), 64, 2};
    survived();
  }));
}

TEST_CASE("pools: a buffer size of zero panics") {
  CHECK(panics([] {
    alignas(64) std::byte memory[1024];
    vtr::buffer_pool pool{std::span<std::byte>(memory), 0, 2};
    survived();
  }));
}

TEST_CASE("pools: in_use() counts the buffers that are lent") {
  vtr::fixed_buffer_pool<100, 3> pool;
  CHECK_EQ(pool.in_use(), 0u);
  auto a = pool.try_acquire();
  auto b = pool.try_acquire();
  CHECK_EQ(pool.in_use(), 2u);
  CHECK_EQ(pool.in_use() + pool.available(), pool.count());
  a.reset();
  CHECK_EQ(pool.in_use(), 1u);
}

TEST_CASE("pools: a Debug build lends no old bytes and no address of the free list") {
  vtr::fixed_buffer_pool<100, 2> pool;
  auto first = pool.try_acquire();
  std::byte* const storage = first.storage();
  std::ranges::fill(first.append(100), std::byte{0x5a});
  first.reset();
#ifdef VTR_DEBUG_FILL
  CHECK(std::ranges::all_of(std::span(storage + 24, 76),
                            [](std::byte b) { return b == std::byte{vtr::returned_byte}; }));
#endif
  auto again = pool.try_acquire();
  REQUIRE(again.storage() == storage);
  const auto bytes = again.append(100);
#ifdef VTR_DEBUG_FILL
  CHECK(std::ranges::all_of(bytes, [](std::byte b) { return b == std::byte{vtr::returned_byte}; }));
#else // nothing is written past the free list's three words
  CHECK(std::ranges::all_of(bytes.subspan(3 * sizeof(void*)),
                            [](std::byte b) { return b == std::byte{0x5a}; }));
#endif
}

TEST_CASE("pools: an exhausted pool returns an empty lease and counts the failure") {
  vtr::fixed_buffer_pool<64, 2> pool;
  auto a = pool.try_acquire();
  auto b = pool.try_acquire();
  REQUIRE(a && b);
  CHECK_EQ(pool.stats().acquire_failures, 0u);
  auto c = pool.try_acquire();
  CHECK(!c);
  CHECK(c.empty());
  auto d = pool.try_acquire();
  CHECK(!d);
  CHECK_EQ(pool.stats().acquire_failures, 2u);
  a.reset();
  auto e = pool.try_acquire(); // a released buffer can be taken again
  CHECK(e);
  CHECK_EQ(pool.stats().acquire_failures, 2u);
}

TEST_CASE("pools: a lease starts empty after the requested headroom") {
  vtr::fixed_buffer_pool<100, 2> pool;
  auto a = pool.try_acquire(16);
  REQUIRE(a);
  CHECK_EQ(a.headroom(), 16u);
  CHECK_EQ(a.size(), 0u);
  a.reset();
  auto b = pool.try_acquire(); // the same buffer, without the old headroom
  CHECK_EQ(b.headroom(), 0u);
}

TEST_CASE("pools: the most recently released buffer is reused first") {
  vtr::fixed_buffer_pool<64, 3> pool;
  auto a = pool.try_acquire();
  auto b = pool.try_acquire();
  std::byte* sa = a.storage();
  std::byte* sb = b.storage();
  a.reset();
  b.reset();
  auto c = pool.try_acquire();
  auto d = pool.try_acquire();
  CHECK(c.storage() == sb);
  CHECK(d.storage() == sa);
}

TEST_CASE("pools: live, cached and reserved bytes and the high-water mark") {
  vtr::fixed_buffer_pool<100, 3> pool;
  CHECK_EQ(pool.stats().reserved_bytes, 300u);
  CHECK_EQ(pool.stats().cached_bytes, 300u);
  CHECK_EQ(pool.stats().live_bytes, 0u);
  CHECK_EQ(pool.available(), 3u);
  {
    auto a = pool.try_acquire();
    auto b = pool.try_acquire();
    CHECK_EQ(pool.stats().live_bytes, 200u);
    CHECK_EQ(pool.stats().cached_bytes, 100u);
    CHECK_EQ(pool.available(), 1u);
  }
  CHECK_EQ(pool.stats().live_bytes, 0u);
  CHECK_EQ(pool.stats().cached_bytes, 300u);
  CHECK_EQ(pool.stats().high_water_live, 200u); // kept after the release
  CHECK_EQ(pool.stats().reserved_bytes, 300u);
}

TEST_CASE("pools: owns() is true for the pool's buffers only") {
  vtr::fixed_buffer_pool<64, 2> pool;
  vtr::fixed_buffer_pool<64, 2> other;
  auto a = pool.try_acquire();
  auto b = other.try_acquire();
  CHECK(pool.owns(a.storage()));
  CHECK(!pool.owns(b.storage()));
  std::byte local{};
  CHECK(!pool.owns(&local));
}

TEST_CASE("pools: leases move without double release") {
  vtr::fixed_buffer_pool<64, 1> pool;
  vtr::lease x = pool.try_acquire();
  vtr::lease y = std::move(x);
  CHECK(x.empty()); // NOLINT(bugprone-use-after-move): moved-from state is specified
  CHECK(!y.empty());
  CHECK_EQ(pool.available(), 0u);
  y = vtr::lease{};
  CHECK_EQ(pool.available(), 1u);
  static_assert(!std::is_copy_constructible_v<vtr::lease>);
  static_assert(!std::is_copy_assignable_v<vtr::lease>);
}

TEST_CASE("pools: releasing a buffer twice panics") {
  CHECK(panics([] {
    vtr::fixed_buffer_pool<64, 2> pool;
    auto r = pool.try_acquire().detach();
    r.release(r.ctx, r.storage);
    r.release(r.ctx, r.storage); // panics
    survived();
  }));
}

TEST_CASE("pools: releasing a foreign or misaligned pointer panics") {
  CHECK(panics([] {
    vtr::fixed_buffer_pool<64, 2> pool;
    auto r = pool.try_acquire().detach();
    std::byte local[64];
    r.release(r.ctx, local);
    survived();
  }));
  CHECK(panics([] {
    vtr::fixed_buffer_pool<64, 2> pool;
    auto r = pool.try_acquire().detach();
    r.release(r.ctx, r.storage + 8);
    survived();
  }));
}

TEST_CASE("pools: destroying a buffer pool with leases out panics") {
  CHECK(panics([] {
    auto* pool = new vtr::fixed_buffer_pool<64, 2>;
    auto r = pool->try_acquire().detach();
    (void)r;
    delete pool; // panics
    survived();
  }));
}
