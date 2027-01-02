// arena_from and pages_from (decision 0251 items 2 and 3): each source, what follows an empty
// pool, a heap with state and one without, and what does not compile.
#include <cstddef>
#include <cstring>
#include <memory>
#include <new>
#include <type_traits>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/limited.hpp>
#include <vtr/arena/arena.hpp>
#include <vtr/arena/arena_from.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/object_pool.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace alloc = vtr::alloc;
using alloc::arena;
using vtr::testing::panics;
using vtr::testing::panics_saying;

namespace {

constexpr std::size_t header = arena::header_bytes;

struct counts {
  int out = 0;                // blocks taken and not given back
  int taken = 0;              // blocks taken in all
  std::size_t last_bytes = 0; // the newest take's size
  std::size_t out_bytes = 0;  // the bytes of the blocks out
};

void* counted_take(counts& c, std::size_t bytes, std::size_t align) noexcept {
  ++c.out;
  ++c.taken;
  c.last_bytes = bytes;
  c.out_bytes += bytes;
  return ::operator new(bytes, std::align_val_t{align}, std::nothrow);
}
void counted_give(counts& c, void* block, std::size_t bytes, std::size_t align) noexcept {
  --c.out;
  c.out_bytes -= bytes;
  ::operator delete(block, std::align_val_t{align});
}

// A heap with state: found through the reference that pages_from keeps.
struct counting_heap {
  counts seen;
  void* allocate(std::size_t bytes, std::size_t align) noexcept {
    return counted_take(seen, bytes, align);
  }
  void deallocate(void* block, std::size_t bytes, std::size_t align) noexcept {
    counted_give(seen, block, bytes, align);
  }
};

// A heap without state: any object of the type is the same heap.
struct shared_heap {
  static inline counts seen;
  void* allocate(std::size_t bytes, std::size_t align) noexcept {
    return counted_take(seen, bytes, align);
  }
  void deallocate(void* block, std::size_t bytes, std::size_t align) noexcept {
    counted_give(seen, block, bytes, align);
  }
};
static_assert(alloc::is_stateless<shared_heap> && !alloc::is_stateless<counting_heap>);

void take_pieces(arena& a, int count, std::size_t bytes) {
  for (int i = 0; i < count; ++i)
    std::memset(a.allocate(bytes), i, bytes);
}

template <class... From>
concept feeds = requires(From&&... from) { alloc::arena_from(static_cast<From &&>(from)...); };

struct page {
  std::byte bytes[4096];
};

// What an empty pool leads to is said at the line, or the line does not compile.
static_assert(!feeds<vtr::buffer_pool&>);
static_assert(feeds<vtr::buffer_pool&, alloc::only_t>);
static_assert(feeds<vtr::buffer_pool&, alloc::then_heap_t>);
static_assert(feeds<vtr::paged_buffer_pool<>&, alloc::then_heap_t>);
static_assert(feeds<vtr::fixed_buffer_pool<1024, 2>&, const alloc::only_t&>);
// A heap that is kept by reference is not a temporary; one known by its type may be.
static_assert(feeds<counting_heap&> && !feeds<counting_heap>);
static_assert(feeds<shared_heap&> && feeds<shared_heap> && feeds<decltype(alloc::default_heap)&>);
static_assert(feeds<vtr::buffer_pool&, counting_heap&> && !feeds<vtr::buffer_pool&, counting_heap>);
// An object pool gives objects, not pages.
static_assert(!feeds<vtr::object_pool<page>&> &&
              !feeds<vtr::object_pool<page>&, alloc::then_heap_t>);
static_assert(!std::is_copy_constructible_v<alloc::standalone_arena> &&
              !std::is_move_constructible_v<alloc::standalone_arena>);

} // namespace

TEST_CASE("arena_from: with `only`, the pool's pages are all there is, and past them the program "
          "ends") {
  vtr::fixed_buffer_pool<1024, 2> pool;
  {
    auto a = alloc::arena_from(pool, alloc::only);
    // Larger than a page, with both pages free.
    CHECK(panics_saying("out of memory: arena, 1025 bytes", [&] { (void)a.allocate(1025); }));
    take_pieces(a, 4, 400); // two a page
    CHECK_EQ(pool.in_use(), 2u);
    CHECK_EQ(a.memory()->stats.pages_taken, 2u);
    CHECK_EQ(a.memory()->stats.runs_taken, 0u);
    CHECK(panics_saying("out of memory: arena, 400 bytes", [&] { (void)a.allocate(400); }));
  }
  CHECK_EQ(pool.in_use(), 0u);
}

TEST_CASE("arena_from: what follows a growing pool at its limit is the heap") {
  using limit = alloc::limited<alloc::pages>;
  limit memory(alloc::page_bytes);
  vtr::paged_buffer_pool<limit&> pool(1024, memory);
  auto a = alloc::arena_from(pool, alloc::then_heap);
  take_pieces(a, 100, 900); // one a page
  CHECK(pool.in_use() > 0u && pool.in_use() < 100u);
  CHECK_EQ(a.memory()->stats.runs_taken, 100u - pool.in_use());
}

TEST_CASE("arena_from: a heap with a limit is none for an arena") {
  using limit = alloc::limited<alloc::pages>;
  CHECK(!feeds<limit&>);
  CHECK(!feeds<vtr::buffer_pool&, limit&>);
}

TEST_CASE("arena_from: with `then_heap`, what the pool cannot give is the default heap's") {
  vtr::fixed_buffer_pool<1024, 2> pool;
  auto a = alloc::arena_from(pool, alloc::then_heap);
  CHECK(a.allocate(5000) != nullptr);
  CHECK_EQ(a.memory()->stats.runs_taken, 1u);
  CHECK_EQ(pool.in_use(), 0u);
  take_pieces(a, 100, 400);
  CHECK_EQ(a.memory()->stats.pages_taken, 2u);
  CHECK_EQ(a.memory()->stats.runs_taken, 49u); // 96 pieces, two a page, and the large one
  CHECK(a.memory()->take == &alloc::default_take);
  a.release();
  CHECK_EQ(pool.in_use(), 0u);
  CHECK_EQ(a.memory()->stats.pages_given, 2u);
  CHECK_EQ(a.memory()->stats.runs_given, 49u);
}

TEST_CASE("arena_from: an empty pool's small pieces share pages from the heap") {
  vtr::fixed_buffer_pool<4096, 1> pool;
  const vtr::lease packet = pool.try_acquire();
  counting_heap heap;
  {
    auto a = alloc::arena_from(pool, heap);
    for (int i = 0; i < 1000; ++i)
      REQUIRE(a.allocate(16) != nullptr);
    CHECK_EQ(heap.seen.taken, 4); // 253 pieces a page
    CHECK_EQ(heap.seen.last_bytes, 4096u);
    a.release();
    CHECK_EQ(heap.seen.out, 0); // to the heap, not kept as a spare
    CHECK_EQ(pool.in_use(), 1u);
  }
  CHECK_EQ(heap.seen.out, 0);
  CHECK_EQ(heap.seen.out_bytes, 0u);
}

TEST_CASE("arena_from: a heap of the caller's follows the pool, with state or without") {
  vtr::fixed_buffer_pool<1024, 1> pool;
  counting_heap heap;
  {
    auto a = alloc::arena_from(pool, heap);
    take_pieces(a, 100, 900);
    CHECK_EQ(pool.in_use(), 1u);
    CHECK_EQ(heap.seen.out, 99);
    CHECK_EQ(heap.seen.last_bytes, 1024u); // one a page
  }
  CHECK_EQ(pool.in_use(), 0u);
  CHECK_EQ(heap.seen.out, 0);
  CHECK_EQ(heap.seen.out_bytes, 0u);

  shared_heap::seen = {};
  {
    auto a = alloc::arena_from(pool, shared_heap{});
    take_pieces(a, 100, 900);
    CHECK_EQ(pool.in_use(), 1u);
    CHECK_EQ(shared_heap::seen.out, 99);
  }
  CHECK_EQ(shared_heap::seen.out, 0);
  CHECK_EQ(shared_heap::seen.out_bytes, 0u);
}

TEST_CASE("arena_from: each block goes back to where it came from, at a rewind and the end") {
  vtr::fixed_buffer_pool<1024, 2> pool;
  counting_heap heap;
  {
    auto a = alloc::arena_from(pool, heap);
    REQUIRE(a.allocate(1024 - header) != nullptr); // fits a buffer to the byte
    CHECK_EQ(pool.in_use(), 1u);
    CHECK_EQ(heap.seen.out, 0);
    const arena::position mark = a.mark();
    REQUIRE(a.allocate(1024 - header + 1) != nullptr); // one byte more: a block of its own
    CHECK_EQ(pool.in_use(), 1u);
    CHECK_EQ(heap.seen.out, 1);
    REQUIRE(a.allocate(16) != nullptr); // the second buffer
    CHECK_EQ(pool.in_use(), 2u);
    REQUIRE(a.allocate(800) != nullptr); // in the buffer it has
    CHECK_EQ(heap.seen.out, 1);
    REQUIRE(a.allocate(800) != nullptr); // no room there, and the pool is empty
    CHECK_EQ(heap.seen.out, 2);
    CHECK_EQ(heap.seen.last_bytes, 1024u);
    a.rewind(mark);
    CHECK_EQ(pool.in_use(), 1u);
    CHECK_EQ(heap.seen.out, 0);
    REQUIRE(a.allocate(5000) != nullptr);
    CHECK_EQ(heap.seen.out, 1);
  }
  CHECK_EQ(pool.in_use(), 0u);
  CHECK_EQ(heap.seen.out, 0);
  CHECK_EQ(heap.seen.out_bytes, 0u);
}

TEST_CASE("arena_from: a heap alone gives pages, of the size asked for, and larger pieces") {
  counting_heap heap;
  {
    auto a = alloc::arena_from(heap);
    CHECK(a.allocate(100) != nullptr);
    CHECK_EQ(heap.seen.last_bytes, 4096u);
    CHECK(a.allocate(5000) != nullptr);
    CHECK_EQ(heap.seen.last_bytes, header + 5000);
    CHECK_EQ(heap.seen.taken, 2);
  }
  CHECK_EQ(heap.seen.out, 0); // the spare page too
  CHECK_EQ(heap.seen.out_bytes, 0u);
  {
    auto a = alloc::arena_from(heap, 512);
    CHECK(a.allocate(100) != nullptr);
    CHECK_EQ(heap.seen.last_bytes, 512u);
  }
  shared_heap::seen = {};
  {
    auto a = alloc::arena_from(shared_heap{}, 512);
    CHECK(a.allocate(100) != nullptr);
    CHECK_EQ(shared_heap::seen.last_bytes, 512u);
    CHECK_EQ(shared_heap::seen.out, 1);
  }
  CHECK_EQ(shared_heap::seen.out, 0);
  auto a = alloc::arena_from(alloc::default_heap);
  take_pieces(a, 100, 5000);
  CHECK_EQ(a.memory()->stats.runs_taken, 100u);
}

TEST_CASE("pages_from: arenas over one supply share its spare page and its counts") {
  counting_heap heap;
  {
    auto pages = alloc::pages_from(heap);
    for (int job = 0; job < 3; ++job) {
      arena a(pages);
      CHECK(a.allocate(100) != nullptr);
    }
    CHECK_EQ(heap.seen.taken, 1);
    CHECK_EQ(pages.stats.arenas, 3u);
    CHECK_EQ(heap.seen.out, 1); // the spare
  }
  CHECK_EQ(heap.seen.out, 0);
}

TEST_CASE("pages_from: a pool whose buffers the arena's header fills panics") {
  vtr::fixed_buffer_pool<header + 15, 1> small; // the arena uses 16 bytes at a time
  vtr::fixed_buffer_pool<header + 16, 1> enough;
  CHECK(panics([&] { (void)alloc::pages_from(small, alloc::only); }));
  CHECK(panics([&] { (void)alloc::pages_from(small, alloc::then_heap); }));
  CHECK(panics([&] { (void)alloc::pages_from(small, shared_heap{}); }));
  auto a = alloc::arena_from(enough, alloc::only);
  CHECK(a.allocate(16) != nullptr);
  CHECK_EQ(enough.in_use(), 1u);
}

TEST_CASE("arena_from: the arena is an alloc::arena, and an object's bytes can be its room") {
  vtr::object_pool<page> objects;
  const auto object = objects.acquire();
  REQUIRE(static_cast<bool>(object));
  arena in_object(object->bytes);
  take_pieces(in_object, 4, 1000);
  CHECK_EQ(in_object.held(), sizeof(page));
  counting_heap heap;
  auto a = alloc::arena_from(heap);
  arena& as_arena = a;
  CHECK(as_arena.make<int>(7) != nullptr);
  CHECK_EQ(heap.seen.out, 1);
}
