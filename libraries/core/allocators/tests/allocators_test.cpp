#include <vtr/allocators/arena.hpp>
#include <vtr/allocators/heap.hpp>
#include <vtr/allocators/testing/provider_contract.hpp>
#include <vtr/testing/testing.hpp>

#include <random>
#include <vector>

using namespace vtr::alloc;

namespace {
// span_provider's shape, but a deallocate() that may throw: not a provider (decision 0096
// item 15), so provider_contract refuses it at compile time.
struct throwing_deallocate {
  std::expected<std::span<std::byte>, alloc_error> allocate(std::size_t, std::size_t) noexcept {
    return std::unexpected(alloc_error::out_of_memory);
  }
  void deallocate(std::span<std::byte>, std::size_t) {}
  [[nodiscard]] std::size_t page_size() const noexcept { return 4096; }
};
} // namespace

TEST_CASE("allocators: a provider whose deallocate may throw is not a memory_provider") {
  // At run time, so a mutation of the concept is killed rather than failing the build.
  CHECK(!memory_provider<throwing_deallocate>);
  CHECK(memory_provider<span_provider>);
}

TEST_CASE("allocators: span provider passes the provider contract") {
  alignas(4096) static std::byte mem[64 * 1024];
  span_provider p(mem);
  auto r = testing::provider_contract(p);
  if (r.failure)
    vtr::testing::write(r.failure);
  CHECK(r.failure == nullptr);
}

TEST_CASE("allocators: region provider passes the provider contract and uses every region") {
  alignas(4096) static std::byte big[64 * 1024], small[16 * 1024], tiny[4096];
  region_provider<2> p;
  CHECK(p.add(big));
  CHECK(p.add(small));
  CHECK(!p.add(tiny)); // full: the span is not used
  CHECK_EQ(p.regions(), 2u);
  CHECK_EQ(p.capacity(), sizeof big + sizeof small);
  auto r = testing::provider_contract(p);
  if (r.failure)
    vtr::testing::write(r.failure);
  CHECK(r.failure == nullptr);
  // First fit in the order added; an allocation that fits only the second region gets it,
  // and one that fits neither (nothing spans two) fails.
  auto a = p.allocate(60 * 1024, 4096);
  REQUIRE(a.has_value());
  CHECK(a->data() == big);
  auto b = p.allocate(12 * 1024, 4096);
  REQUIRE(b.has_value());
  CHECK(b->data() == small);
  CHECK(p.allocate(8 * 1024, 4096).error() == alloc_error::out_of_memory);
  CHECK(p.allocate(4 * 1024, 4096).has_value()); // the rest of `big`
  // Freeing the last allocation of a region gives it back to that region.
  p.deallocate(*b, 4096);
  CHECK(p.allocate(16 * 1024, 4096).has_value());
  CHECK_EQ(p.used(), sizeof big + sizeof small);
}

TEST_CASE("allocators: span arena mark and rewind") {
  alignas(64) static std::byte mem[1024];
  span_arena a(mem);
  void* x = a.allocate(100, 8);
  auto m = a.mark();
  void* y = a.allocate(200, 64);
  CHECK(x && y);
  CHECK_EQ(reinterpret_cast<std::uintptr_t>(y) % 64, 0u);
  a.rewind(m);
  CHECK(a.allocate(200, 64) == y);
  CHECK(a.allocate(2000) == nullptr);
  a.reset();
  CHECK_EQ(a.used(), 0u);
}

namespace {
// A source of one span arena that counts what it lends and refuses a second loan.
struct one_arena_source {
  using arena_type = span_arena;
  alignas(16) std::byte mem[256];
  span_arena arena{mem};
  int lent = 0, released = 0;
  span_arena* acquire() noexcept {
    if (lent != released)
      return nullptr;
    ++lent;
    arena.reset();
    return &arena;
  }
  void release(span_arena* a) noexcept {
    CHECK(a == &arena);
    ++released;
  }
};
static_assert(arena_source<one_arena_source> && arena_allocator<span_arena> &&
              arena_allocator<arena_ref> && arena_allocator<owned_arena>);
} // namespace

TEST_CASE("allocators: arena_ref allocates from the arena it refers to") {
  alignas(16) static std::byte mem[64];
  span_arena a(mem);
  arena_ref r = a;
  CHECK(r.refers_to(&a));
  void* p = r.allocate(40, 8);
  CHECK(p == mem);
  CHECK_EQ(a.used(), 40u);
  CHECK(r.allocate(40, 8) == nullptr); // full
  arena_ref none;
  CHECK(!none.refers_to(&a));
  CHECK(none.allocate(1, 1) == nullptr); // no arena
}

TEST_CASE("allocators: owned_arena gives its arena back once, when destroyed or released") {
  one_arena_source src;
  {
    owned_arena o(src, src.acquire());
    CHECK(bool(o));
    CHECK(o.allocate(100, 16) == src.mem);
    owned_arena moved = std::move(o);
    // The moved-from state is the contract under test: empty.
    CHECK(!o);                          // NOLINT(bugprone-use-after-move)
    CHECK(o.allocate(1, 1) == nullptr); // NOLINT(bugprone-use-after-move): allocates nothing
    CHECK_EQ(src.released, 0);
  }
  CHECK_EQ(src.released, 1);
  owned_arena o(src, src.acquire());
  o.release();
  CHECK_EQ(src.released, 2);
  o.release(); // empty: nothing more given back
  CHECK_EQ(src.released, 2);
  owned_arena none(src, nullptr);
  CHECK(!none);
}

TEST_CASE("allocators: owned_arena assigned over a held arena gives the old one back") {
  one_arena_source a, b;
  owned_arena o(a, a.acquire());
  o = owned_arena(b, b.acquire());
  CHECK_EQ(a.released, 1);
  CHECK_EQ(b.released, 0);
  o = owned_arena();
  CHECK_EQ(b.released, 1);
}

TEST_CASE("allocators: block arenas lend a span arena per block, the region behind it") {
  struct counting_heap {
    alignas(16) std::byte mem[2][512];
    bool used[2] = {};
    int frees = 0;
    void* allocate(std::size_t n, std::size_t) noexcept {
      for (int i = 0; i < 2; ++i)
        if (!used[i] && n <= sizeof mem[i]) {
          used[i] = true;
          return mem[i];
        }
      return nullptr;
    }
    void deallocate(void* p, std::size_t, std::size_t) noexcept {
      for (int i = 0; i < 2; ++i)
        if (p == mem[i])
          used[i] = false;
      ++frees;
    }
  } heap;
  block_arenas<allocator_ref<counting_heap>> src(300, heap);
  static_assert(arena_source<decltype(src)>);
  span_arena* x = src.acquire();
  span_arena* y = src.acquire();
  REQUIRE(x != nullptr);
  REQUIRE(y != nullptr);
  CHECK(src.acquire() == nullptr); // the heap is out of blocks
  CHECK_EQ(x->capacity(), 300u);
  auto* p = static_cast<std::byte*>(x->allocate(300, 1));
  CHECK(p > reinterpret_cast<std::byte*>(x)); // behind the arena object, in the same block
  CHECK(p + 300 <= heap.mem[0] + sizeof heap.mem[0]);
  CHECK(x->allocate(1, 1) == nullptr);
  src.release(x);
  src.release(y);
  CHECK_EQ(heap.frees, 2);
  CHECK(src.acquire() != nullptr);
}

TEST_CASE("allocators: free list heap random workload coalesces fully") {
  alignas(64) static std::byte mem[256 * 1024];
  free_list_heap h(mem);
  const auto cap = h.stats().capacity;
  std::mt19937 rng(42);
  std::vector<std::pair<void*, std::size_t>> live;
  for (int i = 0; i < 20000; ++i) {
    if (live.empty() || rng() % 3) {
      std::size_t n = 1 + rng() % 2000;
      void* p = h.allocate(n, 16);
      if (p) {
        CHECK_EQ(reinterpret_cast<std::uintptr_t>(p) % 16, 0u);
        std::memset(p, i & 0xff, n);
        live.emplace_back(p, n);
      }
    } else {
      std::size_t k = rng() % live.size();
      h.deallocate(live[k].first);
      live[k] = live.back();
      live.pop_back();
    }
  }
  for (auto& [p, n] : live)
    h.deallocate(p);
  CHECK_EQ(h.stats().used, 0u);
  // Fully coalesced: one allocation of nearly the whole capacity succeeds.
  void* big = h.allocate(cap - 64, 16);
  CHECK(big != nullptr);
  h.deallocate(big);
}

TEST_CASE("allocators: heap rejects over-aligned requests") {
  alignas(64) static std::byte mem[4096];
  free_list_heap h(mem);
  CHECK(h.allocate(10, 64) == nullptr);
  CHECK_EQ(h.stats().failures, 1u);
}
