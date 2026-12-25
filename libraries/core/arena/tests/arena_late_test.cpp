// Mistakes an arena shows (decision 0251 items 6 and 7): a mark of another arena in every
// build, and memory read after it went back in a Debug build, which overwrites it. In other
// builds the same cases check that nothing is written.
#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <vtr/arena/arena.hpp>
#include <vtr/arena/arena_from.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace alloc = vtr::alloc;
using alloc::arena;
using vtr::testing::panics;

namespace {

#ifdef VTR_DEBUG_FILL
constexpr bool debug = true;
constexpr unsigned char after = vtr::returned_byte; // what a late read finds
#else
constexpr bool debug = false;
constexpr unsigned char after = 0x5a; // what was written
#endif

// A piece of `count` bytes, each 0x5a.
alloc::arena_array<unsigned char> written(arena& a, std::size_t count) {
  auto piece = a.make_array<unsigned char>(count);
  std::ranges::fill(piece, static_cast<unsigned char>(0x5a));
  return piece;
}
bool all(std::span<const unsigned char> piece, unsigned char value) {
  return !piece.empty() && std::ranges::all_of(piece, [=](unsigned char b) { return b == value; });
}

// A heap that keeps its blocks when they come back, so that a test may read them.
struct keeping_heap {
  alignas(16) std::array<std::byte, 32768> store{};
  std::size_t used = 0;
  void* allocate(std::size_t bytes, std::size_t) noexcept {
    if (bytes > store.size() - used)
      return nullptr;
    void* const block = store.data() + used;
    used += (bytes + 15) / 16 * 16;
    return block;
  }
  void deallocate(void*, std::size_t, std::size_t) noexcept {}
};

} // namespace

TEST_CASE("arena: a rewind to a mark of another arena panics, empty or not") {
  alloc::page_supply pages;
  arena mine(pages);
  arena other(pages);
  const arena::position others_empty = other.mark();
  const arena::position my_empty = mine.mark();
  CHECK(panics([&] { mine.rewind(others_empty); })); // both empty
  REQUIRE(mine.allocate(100) != nullptr);
  CHECK(panics([&] { mine.rewind(others_empty); }));
  REQUIRE(other.allocate(100) != nullptr);
  const arena::position others = other.mark();
  CHECK(panics([&] { mine.rewind(others); }));
  CHECK_EQ(mine.used(), 100u);
  mine.rewind(my_empty);
  CHECK_EQ(mine.used(), 0u);
}

TEST_CASE("arena: only a Debug build notices the mark of an arena gone, for the same buffer") {
  vtr::fixed_buffer_pool<1024, 1> pool;
  arena::position mark;
  {
    auto gone = alloc::arena_from(pool, alloc::only);
    REQUIRE(gone.allocate(100) != nullptr);
    mark = gone.mark();
  }
  auto next = alloc::arena_from(pool, alloc::only);
  REQUIRE(next.allocate(200) != nullptr);
  CHECK_EQ(panics([&] { next.rewind(mark); }), debug);

  alignas(16) std::array<std::byte, 512> room{};
  {
    arena gone(room);
    REQUIRE(gone.allocate(100) != nullptr);
    mark = gone.mark();
  }
  arena in_room(room);
  REQUIRE(in_room.allocate(200) != nullptr);
  CHECK_EQ(panics([&] { in_room.rewind(mark); }), debug);
}

TEST_CASE("arena: one supply's arenas in the same page tell their marks apart in every build") {
  alloc::page_supply pages;
  arena::position mark;
  void* first = nullptr;
  {
    arena gone(pages);
    first = gone.allocate(100);
    mark = gone.mark();
  }
  arena next(pages);
  REQUIRE(first != nullptr);
  REQUIRE(next.allocate(200) == first); // the spare page again
  CHECK(panics([&] { next.rewind(mark); }));
}

TEST_CASE("arena: a Debug build overwrites the page and the run that a release gives back") {
  keeping_heap heap;
  auto pages = alloc::pages_from(heap);
  std::span<unsigned char> alone;
  {
    arena a(pages);
    alone = written(a, 100);
  } // one page, which becomes the spare
  CHECK(all(alone, after));

  arena a(pages);
  const auto in_page = written(a, 100);
  const auto in_run = written(a, 5000);
  CHECK(all(in_page, 0x5a) && all(in_run, 0x5a));
  a.release();
  CHECK(all(in_page, after));
  CHECK(all(in_run, after));
}

TEST_CASE("arena: a Debug build overwrites a caller's room at a release, alone or not") {
  alignas(16) std::array<std::byte, 512> room{};
  keeping_heap heap;
  auto pages = alloc::pages_from(heap);
  arena a(room, &pages);
  auto in_room = written(a, 100);
  a.release();
  CHECK(all(in_room, after));
  in_room = written(a, 100);
  const auto in_page = written(a, 1000);
  a.release();
  CHECK(all(in_room, after));
  CHECK(all(in_page, after));
}

TEST_CASE("arena: a Debug build overwrites what a rewind drops, and nothing before the mark") {
  keeping_heap heap;
  auto pages = alloc::pages_from(heap);
  arena a(pages);
  const auto kept = written(a, 100);
  const arena::position mark = a.mark();
  const auto in_page = written(a, 100);
  a.rewind(mark);
  CHECK(all(kept, 0x5a));
  CHECK(all(in_page, after));

  const auto again = written(a, 3000);
  const auto next_page = written(a, 2000); // more room is left there: it becomes current
  a.rewind(mark);
  CHECK(all(kept, 0x5a));
  CHECK(all(again, after));
  CHECK(all(next_page, after));
}
