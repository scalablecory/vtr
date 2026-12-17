// Typed allocation (arena_operations), mark and rewind through every arena handle,
// arena_handle, and the testing arenas (vtr/allocators/testing/arenas.hpp).
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vtr/allocators/arena.hpp>
#include <vtr/allocators/detail/chunk_carver.hpp>
#include <vtr/allocators/testing/arenas.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::alloc;
using std::string_view_literals::operator""sv;

namespace {
struct point {
  int col, row;
};
struct alignas(64) wide {
  std::uint8_t tag;
};

// A source of one span arena over a fixed buffer, for owned_arena.
struct one_arena {
  using arena_type = span_arena;
  alignas(16) std::array<std::byte, 256> room{};
  span_arena arena{room};
  int lent = 0, returned = 0;
  span_arena* acquire() noexcept {
    ++lent;
    arena.reset();
    return &arena;
  }
  void release(span_arena*) noexcept { ++returned; }
};
static_assert(arena_source<one_arena>);
static_assert(arena_source<testing::test_arenas<2, 64>>);
} // namespace

TEST_CASE("allocators: make constructs a typed object in the arena, nullptr when it is full") {
  alignas(16) std::array<std::byte, 16> room{};
  span_arena arena(room);
  point* p = arena.make<point>(3, 4);
  REQUIRE(p != nullptr);
  CHECK_EQ(p->col, 3);
  CHECK_EQ(p->row, 4);
  CHECK(reinterpret_cast<std::byte*>(p) >= room.data());
  CHECK_EQ(arena.used(), sizeof(point));
  CHECK(arena.make<point>(5, 6) != nullptr);
  CHECK(arena.make<point>(7, 8) == nullptr); // 16 bytes: two points, no third
  // Through each handle.
  arena.reset();
  arena_ref ref(arena);
  int* through_ref = ref.make<int>(42);
  REQUIRE(through_ref != nullptr);
  CHECK_EQ(*through_ref, 42);
  CHECK(arena_ref{}.make<int>(1) == nullptr);
  owned_arena empty;
  CHECK(empty.make<int>(1) == nullptr);
}

TEST_CASE("allocators: make honours the type's alignment") {
  alignas(64) std::array<std::byte, 256> room{};
  span_arena arena(room);
  (void)arena.make<std::uint8_t>(std::uint8_t{1});
  wide* w = arena.make<wide>();
  REQUIRE(w != nullptr);
  CHECK_EQ(reinterpret_cast<std::uintptr_t>(w) % 64, 0u);
}

TEST_CASE("allocators: make_array value-initializes, and refuses a full arena or an overflowing "
          "count") {
  alignas(16) std::array<std::byte, 64> room{};
  room.fill(std::byte{0xff});
  span_arena arena(room);
  const auto ints = arena.make_array<int>(4);
  REQUIRE(ints.data() != nullptr);
  CHECK_EQ(ints.size(), 4u);
  for (const int v : ints)
    CHECK_EQ(v, 0);
  CHECK(arena.make_array<int>(100).data() == nullptr);
  const std::size_t used = arena.used();
  // count * sizeof(point) wraps to 8 bytes, which would fit.
  CHECK(arena.make_array<point>(SIZE_MAX / sizeof(point) + 2).data() == nullptr);
  CHECK_EQ(arena.used(), used); // nothing taken
}

TEST_CASE("allocators: copy puts text in the arena, empty text taking no room") {
  alignas(16) std::array<std::byte, 8> room{};
  span_arena arena(room);
  const std::string source = "abcde";
  const auto copied = arena.copy(source);
  REQUIRE(copied.has_value());
  CHECK_EQ(*copied, "abcde"sv);
  CHECK(copied->data() != source.data());
  CHECK(copied->data() == reinterpret_cast<const char*>(room.data()));
  CHECK(arena.copy("").has_value());
  CHECK_EQ(arena.used(), 5u);
  CHECK(!arena.copy("toolong").has_value());
  CHECK(arena_ref{}.copy("").has_value()); // even with no arena
}

TEST_CASE("allocators: an arena_ref marks and rewinds the arena it refers to") {
  alignas(16) std::array<std::byte, 64> room{};
  span_arena arena(room);
  arena_ref ref(arena);
  (void)ref.allocate(8, 8);
  const arena_mark m = ref.mark();
  CHECK(m.rewindable);
  (void)ref.allocate(24, 8);
  CHECK_EQ(arena.used(), 32u);
  CHECK(ref.rewind(m));
  CHECK_EQ(arena.used(), 8u);
  // The rewound bytes are handed out again.
  void* again = ref.allocate(8, 8);
  CHECK(again == room.data() + 8);
  // No arena: nothing to rewind, and its mark rewinds nothing elsewhere.
  CHECK(!arena_ref{}.mark().rewindable);
  CHECK(!arena_ref{}.rewind(m));
  CHECK(!ref.rewind(arena_ref{}.mark()));
  CHECK_EQ(arena.used(), 16u);
}

TEST_CASE("allocators: an arena that cannot rewind gives marks that rewind nothing") {
  pool_detail::chunk_carver<pages, local> chunks;
  arena_ref ref(chunks);
  const arena_mark m = ref.mark();
  CHECK(!m.rewindable);
  void* p = ref.allocate(64, 16);
  REQUIRE(p != nullptr);
  CHECK(!ref.rewind(m));
  void* q = ref.allocate(64, 16);
  CHECK(q != p); // kept: the first block is still in use
}

TEST_CASE("allocators: an owned_arena marks and rewinds the arena it holds, and nothing once "
          "empty") {
  one_arena source;
  owned_arena held(source, source.acquire());
  (void)held.allocate(16, 16);
  const arena_mark m = held.mark();
  (void)held.make<point>(1, 2);
  CHECK(held.rewind(m));
  CHECK_EQ(source.arena.used(), 16u);
  // Through an arena_ref to the owned_arena, as a server's request::arena() gives.
  arena_ref ref(held);
  const arena_mark m2 = ref.mark();
  (void)ref.allocate(16, 16);
  CHECK(ref.rewind(m2));
  CHECK_EQ(source.arena.used(), 16u);
  held.release();
  CHECK(!held.mark().rewindable);
  CHECK(!held.rewind(m));
  CHECK(!ref.rewind(m2));
  CHECK_EQ(source.returned, 1);
}

TEST_CASE("allocators: arena_handle is a stable object over an arena_ref") {
  static_assert(!std::is_copy_constructible_v<arena_handle>);
  static_assert(!std::is_move_constructible_v<arena_handle>);
  alignas(16) std::array<std::byte, 64> room{};
  span_arena arena(room);
  arena_handle handle{arena_ref(arena)};
  arena_handle& bound = handle; // what a router binds
  const arena_mark m = bound.mark();
  point* p = bound.make<point>(1, 2);
  REQUIRE(p != nullptr);
  CHECK(bound.ref().refers_to(&arena));
  CHECK(bound.copy("xy").has_value());
  CHECK(bound.rewind(m));
  CHECK_EQ(arena.used(), 0u);
}

TEST_CASE("allocators: a failing_arena fails exactly its k-th allocation") {
  testing::failing_arena<64> arena(2);
  CHECK(arena.allocate(8, 8) != nullptr);
  CHECK(arena.allocate(8, 8) == nullptr);
  CHECK(arena.allocate(8, 8) != nullptr);
  CHECK_EQ(arena.allocations, 3u);
  testing::failing_arena<64> never;
  for (int i = 0; i < 4; ++i)
    CHECK(never.allocate(8, 8) != nullptr);
  CHECK(never.holds(never.room.data()));
}

TEST_CASE("allocators: test_arenas counts loans, fails the k-th allocation of each, and poisons "
          "what comes back") {
  auto source = std::make_unique<testing::test_arenas<2, 64>>();
  source->fail_at = 2;
  auto* a = source->acquire();
  REQUIRE(a != nullptr);
  CHECK(a->allocate(8, 8) != nullptr);
  CHECK(a->allocate(8, 8) == nullptr); // the second of this loan
  auto* b = source->acquire();
  REQUIRE(b != nullptr);
  CHECK(b != a);
  CHECK(b->allocate(8, 8) != nullptr); // counted per loan
  CHECK(source->acquire() == nullptr); // both out
  auto* kept = static_cast<unsigned char*>(a->allocate(1, 1));
  REQUIRE(kept != nullptr);
  *kept = 7;
  source->release(a);
  CHECK_EQ(*kept, 0xddu);  // poisoned
  (void)a->allocate(1, 1); // after it went back
  CHECK_EQ(source->stray, 1u);
  CHECK_EQ(source->lent, 2u);
  CHECK_EQ(source->returned, 1u);
  source->at_once = 1;
  CHECK(source->acquire() == nullptr); // one is still out
  source->release(b);
  // A new loan starts empty and counts afresh: its second allocation fails again.
  auto* again = source->acquire();
  REQUIRE(again != nullptr);
  CHECK(again->allocate(56, 8) != nullptr); // the region is empty again
  CHECK(again->allocate(8, 8) == nullptr);  // the loan's second
  CHECK(again->allocate(8, 8) != nullptr);  // room left: only the second failed
  source->release(again);
  source->none = true;
  CHECK(source->acquire() == nullptr);
}
