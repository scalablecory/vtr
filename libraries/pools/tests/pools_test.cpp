#include <sys/wait.h>
#include <type_traits>
#include <unistd.h>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/object_pool.hpp>
#include <vtr/testing/testing.hpp>

namespace {
// Runs `f` in a child process; true if it ended other than by a clean exit (a panic).
// `f` calls survived() right after the step that should panic, so a later failure (in a
// destructor, say) cannot stand in for the one under test.
[[noreturn]] void survived() { vtr::testing::exit_child(0); }
template <class F>
bool dies(F f) {
  const ::pid_t pid = ::fork();
  if (pid == 0) {
    f();
    vtr::testing::exit_child(0);
  }
  int status = 0;
  ::waitpid(pid, &status, 0);
  return !(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}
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
  CHECK(dies([] {
    alignas(64) std::byte memory[vtr::buffer_pool::memory_required(64, 2) - 1];
    vtr::buffer_pool pool{std::span<std::byte>(memory), 64, 2};
    survived();
  }));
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
  CHECK(dies([] {
    vtr::fixed_buffer_pool<64, 2> pool;
    auto r = pool.try_acquire().detach();
    r.release(r.ctx, r.storage);
    r.release(r.ctx, r.storage); // panics
    survived();
  }));
}

TEST_CASE("pools: releasing a foreign or misaligned pointer panics") {
  CHECK(dies([] {
    vtr::fixed_buffer_pool<64, 2> pool;
    auto r = pool.try_acquire().detach();
    std::byte local[64];
    r.release(r.ctx, local);
    survived();
  }));
  CHECK(dies([] {
    vtr::fixed_buffer_pool<64, 2> pool;
    auto r = pool.try_acquire().detach();
    r.release(r.ctx, r.storage + 8);
    survived();
  }));
}

TEST_CASE("pools: destroying a buffer pool with leases out panics") {
  CHECK(dies([] {
    auto* pool = new vtr::fixed_buffer_pool<64, 2>;
    auto r = pool->try_acquire().detach();
    (void)r;
    delete pool; // panics
    survived();
  }));
}

// object_pool

namespace {
struct widget {
  int* counter;
  int value;
  explicit widget(int* c, int v = 0) : counter(c), value(v) { ++*counter; }
  ~widget() { --*counter; }
  widget(const widget&) = delete;
  widget& operator=(const widget&) = delete;
};
} // namespace

TEST_CASE("pools: object pool constructs with the arguments and is bounded") {
  int alive = 0;
  vtr::object_pool<widget, 2> pool;
  static_assert(vtr::object_pool<widget, 2>::capacity() == 2);
  auto a = pool.acquire(&alive, 7);
  auto b = pool.acquire(&alive, 8);
  REQUIRE(a && b);
  CHECK_EQ(a->value, 7);
  CHECK_EQ((*b).value, 8);
  CHECK_EQ(alive, 2);
  CHECK_EQ(pool.live(), 2u);
  auto c = pool.acquire(&alive); // exhausted: empty, nothing constructed
  CHECK(!c);
  CHECK(c.get() == nullptr);
  CHECK_EQ(alive, 2);
  CHECK(pool.create(&alive) == nullptr);
  CHECK_EQ(alive, 2);
}

TEST_CASE("pools: object slots are aligned for the type") {
  struct alignas(64) wide {
    std::byte b[3];
  };
  vtr::object_pool<wide, 3> pool;
  auto a = pool.acquire();
  auto b = pool.acquire();
  auto c = pool.acquire();
  REQUIRE(a && b && c);
  for (auto* p : {a.get(), b.get(), c.get()})
    CHECK_EQ(reinterpret_cast<std::uintptr_t>(p) % 64, 0u);
}

TEST_CASE("pools: a handle destroys its object and frees the slot") {
  int alive = 0;
  vtr::object_pool<widget, 1> pool;
  {
    auto a = pool.acquire(&alive);
    CHECK_EQ(alive, 1);
  }
  CHECK_EQ(alive, 0);
  CHECK_EQ(pool.live(), 0u);
  auto b = pool.acquire(&alive); // the slot is free again
  CHECK(b);
  b.reset();
  CHECK(!b);
  CHECK_EQ(alive, 0);
  b.reset(); // a second reset does nothing
  CHECK_EQ(pool.live(), 0u);
}

TEST_CASE("pools: handles move; assignment releases the object held before") {
  int alive = 0;
  vtr::object_pool<widget, 2> pool;
  auto a = pool.acquire(&alive, 1);
  auto b = pool.acquire(&alive, 2);
  vtr::pool_ptr<widget> c = std::move(a);
  CHECK(!a); // NOLINT(bugprone-use-after-move): moved-from state is specified
  CHECK_EQ(c->value, 1);
  c = std::move(b); // widget 1 is destroyed
  CHECK_EQ(alive, 1);
  CHECK_EQ(c->value, 2);
  CHECK_EQ(pool.live(), 1u);
  auto& self = c;
  c = std::move(self); // self-assignment keeps the object
  CHECK(c);
  CHECK_EQ(alive, 1);
  static_assert(!std::is_copy_constructible_v<vtr::pool_ptr<widget>>);
}

TEST_CASE("pools: create and destroy without handles") {
  int alive = 0;
  vtr::object_pool<widget, 1> pool;
  widget* raw = pool.create(&alive, 3);
  REQUIRE(raw);
  CHECK_EQ(raw->value, 3);
  CHECK_EQ(pool.live(), 1u);
  pool.destroy(raw);
  CHECK_EQ(alive, 0);
  CHECK_EQ(pool.live(), 0u);
  CHECK(pool.create(&alive) != nullptr);
  pool.destroy(raw); // the same slot again
}

TEST_CASE("pools: destroying an object twice or one not from the pool panics") {
  CHECK(dies([] {
    int alive = 0;
    vtr::object_pool<widget, 2> pool;
    widget* w = pool.create(&alive);
    pool.destroy(w);
    pool.destroy(w); // panics
    survived();
  }));
  CHECK(dies([] {
    int alive = 0;
    vtr::object_pool<widget, 2> pool;
    widget outside(&alive);
    pool.destroy(&outside); // panics
    survived();
  }));
}

TEST_CASE("pools: destroying an object pool with objects live panics") {
  CHECK(dies([] {
    int alive = 0;
    auto* pool = new vtr::object_pool<widget, 2>;
    (void)pool->create(&alive);
    delete pool; // panics
    survived();
  }));
}
