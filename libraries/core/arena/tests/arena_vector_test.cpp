// arena_vector (decision 0251 item 4): order, growth in place and into a new piece, growth
// near the memory's end, refusals that change nothing, its own elements as arguments, moves.
#include <array>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/arena/arena.hpp>
#include <vtr/arena/arena_from.hpp>
#include <vtr/arena/arena_vector.hpp>
#include <vtr/arena/testing/memory.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace alloc = vtr::alloc;
using alloc::arena;
using alloc::arena_vector;
using alloc::testing::test_memory;
using vtr::testing::panics;

namespace {

// Whether the list holds 0, 1, 2 and so on, `count` of them.
bool counts_up(const arena_vector<int>& list, int count) {
  if (list.size() != static_cast<std::size_t>(count))
    return false;
  for (int i = 0; i < count; ++i)
    if (list[static_cast<std::size_t>(i)] != i)
      return false;
  return true;
}

struct wide { // aligned to more than the arena's own 16
  alignas(64) int value;
};

template <class Text>
constexpr bool takes = requires(arena_vector<char>& list, Text text) { list.append(text); };

static_assert(std::ranges::contiguous_range<arena_vector<int>>);
static_assert(std::ranges::contiguous_range<const arena_vector<int>>);
static_assert(std::is_convertible_v<arena_vector<int>&, std::span<const int>>);
static_assert(!std::is_copy_constructible_v<arena_vector<int>>);

} // namespace

TEST_CASE("arena_vector: elements lie side by side in the order they were added") {
  test_memory memory(nullptr, 4096);
  arena a(memory);
  arena_vector<int> list(a);
  CHECK(list.empty());
  CHECK_EQ(memory.takes, 0u);
  for (int i = 0; i < 5000; ++i)
    REQUIRE(list.push_back(i));
  CHECK(counts_up(list, 5000));
  CHECK_EQ(list.front(), 0);
  CHECK_EQ(list.back(), 4999);
  CHECK_EQ(std::span<const int>(list).size(), 5000u);
}

TEST_CASE("arena_vector: the newest piece grows where it is") {
  test_memory memory(nullptr, 4096);
  arena a(memory);
  arena_vector<int> list(a);
  REQUIRE(list.push_back(0));
  CHECK_EQ(list.capacity(), 16u); // 64 bytes
  const int* const first = list.data();
  for (int i = 1; i < 500; ++i)
    REQUIRE(list.push_back(i));
  CHECK(list.data() == first);
  CHECK_EQ(a.used(), list.capacity() * sizeof(int));
  CHECK_EQ(memory.takes, 1u);
}

TEST_CASE("arena_vector: with a piece behind it, the list moves to one twice the size") {
  test_memory memory(nullptr, 4096);
  arena a(memory);
  arena_vector<int> list(a);
  for (int i = 0; i < 16; ++i)
    REQUIRE(list.push_back(i));
  const int* const first = list.data();
  REQUIRE(a.allocate(1) != nullptr);
  REQUIRE(list.push_back(16));
  CHECK(list.data() != first);
  CHECK_EQ(list.capacity(), 32u);
  CHECK(counts_up(list, 17));
}

TEST_CASE("arena_vector: where twice the size is not to be had, it grows by less") {
  vtr::fixed_buffer_pool<1024, 1> pool;
  auto a = alloc::arena_from(pool, alloc::only);
  arena_vector<int> list(a);
  int added = 0;
  for (; added < 129; ++added)
    REQUIRE(list.push_back(added));
  // The page has room for fewer than 256, so half of the doubling, and not one element.
  CHECK_EQ(list.capacity(), 192u);
  while (added < 10'000 && list.push_back(added))
    ++added;
  // All of the page but the header, and no element lost.
  CHECK_EQ(static_cast<std::size_t>(added), (1024 - arena::header_bytes) / sizeof(int));
  CHECK(counts_up(list, added));
}

TEST_CASE("arena_vector: a refusal leaves the list as it was, and it goes on after") {
  test_memory memory; // each piece is a run: no growth in place
  arena a(memory);
  arena_vector<int> list(a);
  for (int i = 0; i < 16; ++i)
    REQUIRE(list.push_back(i));
  const int* const first = list.data();
  memory.none = true;
  const int more[] = {16, 17, 18};
  CHECK(!list.push_back(16));
  CHECK(!list.append(more));
  CHECK(!list.reserve(17));
  CHECK(list.data() == first);
  CHECK_EQ(list.capacity(), 16u);
  CHECK(counts_up(list, 16));
  memory.none = false;
  CHECK(list.append(more));
  CHECK(counts_up(list, 19));
}

TEST_CASE("arena_vector: a count no memory could hold is refused without a piece taken") {
  test_memory memory;
  arena a(memory);
  arena_vector<int> list(a);
  REQUIRE(list.push_back(1));
  const std::size_t takes = memory.takes;
  CHECK(!list.reserve(SIZE_MAX));
  CHECK(!list.reserve(SIZE_MAX / sizeof(int) + 2)); // its bytes wrap to 4
  CHECK(!list.reserve(alloc::max_request / sizeof(int) + 1));
  CHECK_EQ(memory.takes, takes);
  CHECK_EQ(list.size(), 1u);
}

TEST_CASE("arena_vector: append takes all, an empty span, and text without its 0") {
  test_memory memory(nullptr, 4096);
  arena a(memory);
  arena_vector<char> text(a);
  CHECK(text.append(""));
  CHECK_EQ(memory.takes, 0u);
  CHECK(text.append("hello"));
  CHECK(text.append(std::string_view(", world")));
  CHECK(text.push_back('!'));
  CHECK(std::string_view(text) == "hello, world!");
  arena_vector<int> list(a);
  CHECK(list.append({}));
  const int more[] = {0, 1, 2};
  CHECK(list.append(more));
  CHECK(counts_up(list, 3));
}

TEST_CASE("arena_vector: append takes every kind of text whole, zeros inside it too") {
  test_memory memory;
  arena a(memory);
  arena_vector<char> text(a);
  const std::string owned = "a string, ";
  REQUIRE(text.append(owned));
  REQUIRE(text.append("a\0b"));
  const std::array<char, 2> array{'x', 'y'}; // no 0 at its end
  REQUIRE(text.append(array));
  const char* const pointer = "z";
  REQUIRE(text.append(pointer));
  CHECK(std::string_view(text) == std::string_view("a string, a\0bxyz", 16));
  static const char no_text[4] = {'a', 'b', 'c', 'd'};
  CHECK(panics([&] { (void)text.append(no_text); }));
  CHECK(!takes<char (&)[4]>); // what a char array written to holds is not known
  CHECK(takes<const char (&)[4]> && takes<std::string>);
}

TEST_CASE("arena_vector: elements it was cut back from can be added again") {
  test_memory memory;
  arena a(memory);
  arena_vector<int> list(a);
  for (int i = 0; i < 10; ++i)
    REQUIRE(list.push_back(i));
  const std::span<const int> tail(list.data() + 2, 8);
  list.truncate(1);
  REQUIRE(list.append(tail)); // from one place further on, over itself
  CHECK_EQ(list.size(), 9u);
  for (std::size_t i = 1; i < 9; ++i)
    CHECK_EQ(list[i], static_cast<int>(i + 1));
}

TEST_CASE("arena_vector: one refused growth is one refusal, and a smaller one granted is none") {
  vtr::fixed_buffer_pool<4096, 1> pool;
  auto a = alloc::arena_from(pool, alloc::only);
  arena_vector<int> list(a);
  while (list.size() < 5000 && list.push_back(0)) {
  }
  // The buffer's last bytes are reached by growing by less than the list's size.
  CHECK_EQ(list.size(), (4096 - arena::header_bytes) / sizeof(int));
  CHECK_EQ(a.memory()->stats.refusals, 1u);
  CHECK(!list.push_back(0));
  CHECK_EQ(a.memory()->stats.refusals, 2u);

  alignas(16) std::byte room[256];
  arena alone(room); // with no supply there is nothing to count in
  arena_vector<int> in_room(alone);
  while (in_room.size() < 5000 && in_room.push_back(0)) {
  }
  CHECK_EQ(in_room.size(), (256 - arena::header_bytes) / sizeof(int));
}

TEST_CASE("arena_vector: a list that moves each time holds at most four times its bytes") {
  test_memory memory;
  arena a(memory);
  arena_vector<int> list(a);
  for (int i = 0; i < 65537; ++i)
    REQUIRE(list.push_back(i));
  CHECK_EQ(a.used(), 2 * list.capacity() * sizeof(int) - 64);
  CHECK(a.used() <= 4 * list.size() * sizeof(int));
  CHECK(a.used() > 3 * list.size() * sizeof(int));
}

TEST_CASE("arena_vector: its own elements can be added while it moves") {
  test_memory memory; // each growth moves it, and the old piece stays until the release
  arena a(memory);
  arena_vector<int> list(a);
  for (int i = 0; i < 16; ++i)
    REQUIRE(list.push_back(i));
  REQUIRE(list.push_back(list.front()));
  CHECK_EQ(list.back(), 0);
  list.truncate(16);
  REQUIRE(list.append(list));
  REQUIRE(list.append(list));
  CHECK_EQ(list.size(), 64u);
  for (std::size_t i = 0; i < 64; ++i)
    CHECK_EQ(list[i], static_cast<int>(i % 16));
}

TEST_CASE("arena_vector: reserve holds the list in place up to its count") {
  test_memory memory;
  arena a(memory);
  arena_vector<int> list(a);
  REQUIRE(list.reserve(100));
  CHECK(list.capacity() >= 100u);
  const int* const first = list.data();
  for (int i = 0; i < 100; ++i)
    REQUIRE(list.push_back(i));
  CHECK(list.data() == first);
  CHECK_EQ(memory.takes, 1u);
  CHECK(list.reserve(50));
  CHECK_EQ(memory.takes, 1u);
}

TEST_CASE("arena_vector: truncate, pop_back and clear drop elements and keep the room") {
  test_memory memory;
  arena a(memory);
  arena_vector<int> list(a);
  for (int i = 0; i < 10; ++i)
    REQUIRE(list.push_back(i));
  list.truncate(20);
  CHECK(counts_up(list, 10));
  list.truncate(5);
  CHECK(counts_up(list, 5));
  list.pop_back();
  CHECK(counts_up(list, 4));
  list.clear();
  CHECK(list.empty());
  CHECK_EQ(list.capacity(), 16u);
  CHECK(panics([&] { list.pop_back(); }));
  CHECK(panics([&] { (void)list.back(); }));
  CHECK(panics([&] { (void)list[0]; }));
}

TEST_CASE("arena_vector: a moved list takes its elements along and leaves an empty one") {
  test_memory memory;
  arena a(memory);
  arena other(memory);
  arena_vector<int> list(a);
  for (int i = 0; i < 20; ++i)
    REQUIRE(list.push_back(i));
  arena_vector<int> moved(std::move(list));
  CHECK(counts_up(moved, 20));
  CHECK(list.empty()); // NOLINT(bugprone-use-after-move): empty by contract
  CHECK_EQ(list.capacity(), 0u);
  arena_vector<int> assigned(other);
  REQUIRE(assigned.push_back(9));
  assigned = std::move(moved);
  CHECK(counts_up(assigned, 20));
  CHECK(moved.empty()); // NOLINT(bugprone-use-after-move): empty by contract
  const std::size_t used = other.used();
  REQUIRE(assigned.reserve(100)); // from its elements' arena
  CHECK_EQ(other.used(), used);
  CHECK(moved.push_back(0)); // NOLINT(bugprone-use-after-move): and usable
  CHECK(counts_up(moved, 1));
}

TEST_CASE("arena_vector: elements keep their type's alignment, in place and moved") {
  test_memory memory(nullptr, 4096);
  arena a(memory);
  arena_vector<wide> list(a);
  for (int i = 0; i < 100; ++i) {
    REQUIRE(list.push_back(wide{i}));
    REQUIRE(reinterpret_cast<std::uintptr_t>(list.data()) % 64 == 0);
    REQUIRE(a.allocate(1) != nullptr);
  }
  for (int i = 0; i < 100; ++i)
    CHECK_EQ(list[static_cast<std::size_t>(i)].value, i);
}
