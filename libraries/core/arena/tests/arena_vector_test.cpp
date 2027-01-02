// arena_vector (decision 0251 item 4): order, growth in place and into a new piece, a full
// arena, its own elements as arguments, moves.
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
using vtr::testing::panics_saying;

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

// Adds the numbers from the list's size up to `count`.
void count_up_to(arena_vector<int>& list, int count) {
  for (int i = static_cast<int>(list.size()); i < count; ++i)
    list.push_back(i);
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
  count_up_to(list, 5000);
  CHECK(counts_up(list, 5000));
  CHECK_EQ(list.front(), 0);
  CHECK_EQ(list.back(), 4999);
  CHECK_EQ(std::span<const int>(list).size(), 5000u);
}

TEST_CASE("arena_vector: the newest piece grows where it is") {
  test_memory memory(nullptr, 4096);
  arena a(memory);
  arena_vector<int> list(a);
  list.push_back(0);
  CHECK_EQ(list.capacity(), 16u); // 64 bytes
  const int* const first = list.data();
  count_up_to(list, 500);
  CHECK(list.data() == first);
  CHECK_EQ(a.used(), list.capacity() * sizeof(int));
  CHECK_EQ(memory.takes, 1u);
}

TEST_CASE("arena_vector: with a piece behind it, the list moves to one twice the size") {
  test_memory memory(nullptr, 4096);
  arena a(memory);
  arena_vector<int> list(a);
  count_up_to(list, 16);
  const int* const first = list.data();
  REQUIRE(a.allocate(1) != nullptr);
  list.push_back(16);
  CHECK(list.data() != first);
  CHECK_EQ(list.capacity(), 32u);
  CHECK(counts_up(list, 17));
}

TEST_CASE("arena_vector: a list that no longer fits into the arena ends the program") {
  vtr::fixed_buffer_pool<1024, 1> pool;
  auto a = alloc::arena_from(pool, alloc::only);
  arena_vector<int> list(a);
  constexpr int fits = (1024 - arena::header_bytes) / sizeof(int);
  list.reserve(fits); // all of the page but the header
  CHECK_EQ(list.capacity(), static_cast<std::size_t>(fits));
  count_up_to(list, fits);
  CHECK(counts_up(list, fits));
  const std::string told =
      "out of memory: arena, " + std::to_string(2 * fits * sizeof(int)) + " bytes";
  CHECK(panics_saying(told.c_str(), [&] { list.push_back(0); }));
}

TEST_CASE("arena_vector: a count no memory could hold ends the program, also where its bytes "
          "wrap") {
  test_memory memory(nullptr, 4096);
  arena a(memory);
  arena_vector<int> list(a);
  list.push_back(1);
  const std::string most = "out of memory: arena, " + std::to_string(SIZE_MAX) + " bytes";
  CHECK(panics_saying(most.c_str(), [&] { list.reserve(SIZE_MAX); }));
  CHECK(panics_saying(most.c_str(), [&] { list.reserve(SIZE_MAX / sizeof(int) + 2); }));
  // More elements than a size can count, with those the list has.
  const std::span<const char> endless(reinterpret_cast<const char*>(list.data()), SIZE_MAX);
  arena_vector<char> text(a);
  text.push_back('a');
  CHECK(panics_saying(most.c_str(), [&] { text.append(endless); }));
}

TEST_CASE("arena_vector: append takes all, an empty span, and text without its 0") {
  test_memory memory(nullptr, 4096);
  arena a(memory);
  arena_vector<char> text(a);
  text.append("");
  CHECK_EQ(memory.takes, 0u);
  text.append("hello");
  text.append(std::string_view(", world"));
  text.push_back('!');
  CHECK(std::string_view(text) == "hello, world!");
  arena_vector<int> list(a);
  list.append({});
  const int more[] = {0, 1, 2};
  list.append(more);
  CHECK(counts_up(list, 3));
}

TEST_CASE("arena_vector: append takes every kind of text whole, zeros inside it too") {
  test_memory memory;
  arena a(memory);
  arena_vector<char> text(a);
  const std::string owned = "a string, ";
  text.append(owned);
  text.append("a\0b");
  const std::array<char, 2> array{'x', 'y'}; // no 0 at its end
  text.append(array);
  const char* const pointer = "z";
  text.append(pointer);
  CHECK(std::string_view(text) == std::string_view("a string, a\0bxyz", 16));
  static const char no_text[4] = {'a', 'b', 'c', 'd'};
  CHECK(panics([&] { text.append(no_text); }));
  CHECK(!takes<char (&)[4]>); // what a char array written to holds is not known
  CHECK(takes<const char (&)[4]> && takes<std::string>);
}

TEST_CASE("arena_vector: elements it was cut back from can be added again") {
  test_memory memory;
  arena a(memory);
  arena_vector<int> list(a);
  count_up_to(list, 10);
  const std::span<const int> tail(list.data() + 2, 8);
  list.truncate(1);
  list.append(tail); // from one place further on, over itself
  CHECK_EQ(list.size(), 9u);
  for (std::size_t i = 1; i < 9; ++i)
    CHECK_EQ(list[i], static_cast<int>(i + 1));
}

TEST_CASE("arena_vector: a list that moves each time holds at most four times its bytes") {
  test_memory memory;
  arena a(memory);
  arena_vector<int> list(a);
  count_up_to(list, 65537);
  CHECK_EQ(a.used(), 2 * list.capacity() * sizeof(int) - 64);
  CHECK(a.used() <= 4 * list.size() * sizeof(int));
  CHECK(a.used() > 3 * list.size() * sizeof(int));
}

TEST_CASE("arena_vector: its own elements can be added while it moves") {
  test_memory memory; // each growth moves it, and the old piece stays until the release
  arena a(memory);
  arena_vector<int> list(a);
  count_up_to(list, 16);
  list.push_back(list.front());
  CHECK_EQ(list.back(), 0);
  list.truncate(16);
  list.append(list);
  list.append(list);
  CHECK_EQ(list.size(), 64u);
  for (std::size_t i = 0; i < 64; ++i)
    CHECK_EQ(list[i], static_cast<int>(i % 16));
}

TEST_CASE("arena_vector: reserve holds the list in place up to its count") {
  test_memory memory;
  arena a(memory);
  arena_vector<int> list(a);
  list.reserve(100);
  CHECK(list.capacity() >= 100u);
  const int* const first = list.data();
  count_up_to(list, 100);
  CHECK(list.data() == first);
  CHECK_EQ(memory.takes, 1u);
  list.reserve(50);
  CHECK_EQ(memory.takes, 1u);
}

TEST_CASE("arena_vector: truncate, pop_back and clear drop elements and keep the room") {
  test_memory memory;
  arena a(memory);
  arena_vector<int> list(a);
  count_up_to(list, 10);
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
  count_up_to(list, 20);
  arena_vector<int> moved(std::move(list));
  CHECK(counts_up(moved, 20));
  CHECK(list.empty()); // NOLINT(bugprone-use-after-move): empty by contract
  CHECK_EQ(list.capacity(), 0u);
  arena_vector<int> assigned(other);
  assigned.push_back(9);
  assigned = std::move(moved);
  CHECK(counts_up(assigned, 20));
  CHECK(moved.empty()); // NOLINT(bugprone-use-after-move): empty by contract
  const std::size_t used = other.used();
  assigned.reserve(100); // from its elements' arena
  CHECK_EQ(other.used(), used);
  moved.push_back(0); // NOLINT(bugprone-use-after-move): and usable
  CHECK(counts_up(moved, 1));
}

TEST_CASE("arena_vector: elements keep their type's alignment, in place and moved") {
  test_memory memory(nullptr, 4096);
  arena a(memory);
  arena_vector<wide> list(a);
  for (int i = 0; i < 100; ++i) {
    list.push_back(wide{i});
    REQUIRE(reinterpret_cast<std::uintptr_t>(list.data()) % 64 == 0);
    REQUIRE(a.allocate(1) != nullptr);
  }
  for (int i = 0; i < 100; ++i)
    CHECK_EQ(list[static_cast<std::size_t>(i)].value, i);
}
