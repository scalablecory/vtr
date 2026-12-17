// object_pool: objects built in place in slots of a growing pool, owned by pool_ptr handles;
// growth past a slab and give-back with one spare, a refusing allocator, a throwing
// constructor, and the panic of a pool destroyed with objects live.
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/allocators/pages.hpp>
#include <vtr/pools/object_pool.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace {

struct widget {
  int* counter;
  int value;
  explicit widget(int* c, int v = 0) noexcept : counter(c), value(v) { ++*counter; }
  ~widget() { --*counter; }
  widget(const widget&) = delete;
  widget& operator=(const widget&) = delete;
};

// An object whose constructor throws when asked to.
struct fragile {
  explicit fragile(bool fail) {
    if (fail)
      throw std::runtime_error("fragile");
  }
};

// An allocator over the hosted pages that refuses every run while `refuse` is set, and
// counts the runs it holds.
struct refusing {
  bool* refuse;
  std::size_t* held;
  void* allocate(std::size_t bytes, std::size_t align) noexcept {
    if (*refuse)
      return nullptr;
    void* p = vtr::alloc::pages::allocate(bytes, align);
    if (p != nullptr)
      ++*held;
    return p;
  }
  void deallocate(void* p, std::size_t bytes, std::size_t align) noexcept {
    --*held;
    vtr::alloc::pages::deallocate(p, bytes, align);
  }
};
static_assert(vtr::alloc::allocator<refusing>);

// A pool with static storage is constant-initialized: no initializer code.
constinit vtr::object_pool<widget> static_objects;

// Ends a panics() child right after the step that should have panicked.
[[noreturn]] void survived() { vtr::testing::exit_child(0); }

} // namespace

TEST_CASE("pools: object pool constructs with the arguments and takes nothing before") {
  int alive = 0;
  vtr::object_pool<widget> pool;
  CHECK_EQ(pool.slabs().taken, 0u);
  auto a = pool.acquire(&alive, 7);
  auto b = pool.acquire(&alive, 8);
  REQUIRE(a && b);
  CHECK(a.get() != b.get());
  CHECK_EQ(a->value, 7);
  CHECK_EQ((*b).value, 8);
  CHECK_EQ(alive, 2);
  CHECK_EQ(pool.live(), 2u);
  CHECK_EQ(pool.slabs().taken, 1u);
  auto from_static = static_objects.acquire(&alive, 9);
  REQUIRE(from_static);
  CHECK_EQ(from_static->value, 9);
}

TEST_CASE("pools: object pool grows past a slab and gives empty slabs back with one spare") {
  int alive = 0;
  vtr::object_pool<widget> pool;
  const std::size_t per_slab = pool.slots_per_slab();
  REQUIRE(per_slab >= 4u);
  std::vector<vtr::pool_ptr<widget>> held;
  for (std::size_t i = 0; i < 3 * per_slab + 1; ++i) {
    held.push_back(pool.acquire(&alive, static_cast<int>(i)));
    REQUIRE(held.back());
  }
  CHECK_EQ(pool.slabs().slabs, 4u);
  CHECK_EQ(pool.live(), 3 * per_slab + 1);
  bool distinct = true; // every object its own slot, its value intact
  for (std::size_t i = 0; i < held.size(); ++i)
    distinct &= held[i]->value == static_cast<int>(i);
  CHECK(distinct);
  held.clear();
  CHECK_EQ(alive, 0);
  CHECK_EQ(pool.live(), 0u);
  CHECK(pool.slabs().slabs <= 2u); // the current slab and at most one spare
  CHECK(pool.slabs().given_back >= 2u);
}

TEST_CASE("pools: object slots are aligned for the type") {
  struct alignas(64) wide {
    std::byte b[3];
  };
  vtr::object_pool<wide> pool;
  auto a = pool.acquire();
  auto b = pool.acquire();
  auto c = pool.acquire();
  REQUIRE(a && b && c);
  for (auto* p : {a.get(), b.get(), c.get()})
    CHECK_EQ(reinterpret_cast<std::uintptr_t>(p) % 64, 0u);
}

TEST_CASE("pools: an object pool whose allocator refuses gives an empty handle") {
  int alive = 0;
  bool refuse = true;
  std::size_t held = 0;
  {
    vtr::object_pool<widget, refusing> pool(refusing{&refuse, &held});
    auto a = pool.acquire(&alive, 1);
    CHECK(!a);
    CHECK(a.get() == nullptr);
    CHECK_EQ(alive, 0); // nothing constructed
    CHECK_EQ(pool.stats().acquire_failures, 1u);
    CHECK_EQ(pool.slabs().refusals, 1u);
    refuse = false; // pages return: served again
    auto b = pool.acquire(&alive, 2);
    REQUIRE(b);
    CHECK_EQ(b->value, 2);
    CHECK_EQ(held, 1u);
  }
  CHECK_EQ(alive, 0);
  CHECK_EQ(held, 0u); // the destructor gave the slab back
}

TEST_CASE("pools: a handle destroys its object and frees the slot") {
  int alive = 0;
  vtr::object_pool<widget> pool;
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
  vtr::object_pool<widget> pool;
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

TEST_CASE("pools: a constructor that throws gives its slot back") {
  vtr::object_pool<fragile> pool;
  static_assert(!noexcept(pool.acquire(true)));
  static_assert(noexcept(std::declval<vtr::object_pool<widget>&>().acquire(nullptr)));
  bool thrown = false;
  using maker = vtr::pool_ptr<fragile> (*)(vtr::object_pool<fragile>&, bool);
  const volatile maker make =
      +[](vtr::object_pool<fragile>& p, bool fail) { return p.acquire(fail); };
  try {
    auto lost = make(pool, true);
  } catch (const std::runtime_error&) {
    thrown = true;
  }
  CHECK(thrown);
  CHECK_EQ(pool.live(), 0u);
  CHECK_EQ(pool.stats().live_bytes, 0u);
  auto kept = make(pool, false);
  CHECK(kept);
  CHECK_EQ(pool.live(), 1u);
}

TEST_CASE("pools: destroying an object pool with objects live panics") {
  CHECK(vtr::testing::panics([] {
    int alive = 0;
    auto* pool = new vtr::object_pool<widget>;
    auto* kept = new vtr::pool_ptr<widget>(pool->acquire(&alive)); // never reset
    (void)kept;
    delete pool; // panics
    survived();
  }));
}
