// arena_allocator: a std::vector in an arena, with elements that have a destructor; what goes
// back at once, a full arena, and which containers may exchange their memory.
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/arena/arena_allocator.hpp>
#include <vtr/arena/testing/memory.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace alloc = vtr::alloc;
using alloc::arena;
using alloc::arena_allocator;
using alloc::arena_std_vector;
using alloc::testing::test_memory;
using vtr::testing::panics_saying;

namespace {

// Counts those that live, and can only be moved.
class counted {
public:
  counted(int& live, int value) : live_(&live), value_(value) { ++live; }
  counted(counted&& from) noexcept : live_(from.live_), value_(from.value_) { ++*live_; }
  counted& operator=(counted&&) = delete;
  ~counted() { --*live_; }
  [[nodiscard]] int value() const { return value_; }

private:
  int* live_;
  int value_;
};

struct wide { // aligned to more than the arena's own 16
  alignas(64) int value = 0;
};

static_assert(std::is_convertible_v<arena&, arena_allocator<int>>);
static_assert(!std::is_default_constructible_v<arena_allocator<int>>); // which arena?

} // namespace

TEST_CASE("arena_allocator: a vector of elements with a destructor lies in the arena") {
  test_memory memory(nullptr, 4096);
  arena a(memory);
  int live = 0;
  {
    arena_std_vector<counted> list(a);
    CHECK_EQ(memory.takes, 0u);
    for (int i = 0; i < 100; ++i)
      list.emplace_back(live, i);
    CHECK_EQ(live, 100);
    for (int i = 0; i < 100; ++i)
      CHECK_EQ(list[static_cast<std::size_t>(i)].value(), i);
    CHECK(a.used() >= 100 * sizeof(counted));
  }
  CHECK_EQ(live, 0);
  a.release();
  CHECK_EQ(memory.live, 0u);
}

TEST_CASE("arena_allocator: the newest piece is free again at once, an older one with the arena") {
  test_memory memory(nullptr, 4096);
  arena a(memory);
  {
    arena_std_vector<int> list(a);
    list.reserve(10);
    CHECK_EQ(a.used(), 10 * sizeof(int));
  }
  CHECK_EQ(a.used(), 0u);
  {
    arena_std_vector<int> first(a);
    first.reserve(8);
    CHECK(a.allocate(16, 16) != nullptr);
  }
  CHECK_EQ(a.used(), 8 * sizeof(int) + 16);
}

TEST_CASE("arena_allocator: a list that the arena has no room for ends the program") {
  alignas(16) std::array<std::byte, 256> room;
  arena a(room);
  arena_std_vector<int> list(a);
  list.reserve(10);
  CHECK(panics_saying("out of memory: arena, 400 bytes", [&] { list.reserve(100); }));
  // A count whose bytes wrap to those of one element.
  arena_allocator<wide> wides(a);
  const std::string told = "out of memory: arena, " + std::to_string(SIZE_MAX) + " bytes";
  CHECK(panics_saying(told.c_str(), [&] { (void)wides.allocate(SIZE_MAX / 64 + 2); }));
}

TEST_CASE("arena_allocator: elements are aligned as their type asks") {
  test_memory memory(nullptr, 4096);
  arena a(memory);
  CHECK(a.allocate(1, 1) != nullptr);
  arena_std_vector<wide> list(a);
  list.resize(3);
  for (const wide& each : list)
    CHECK_EQ(reinterpret_cast<std::size_t>(&each) % 64, 0u);
}

TEST_CASE("arena_allocator: a moved vector takes its arena along, and another arena's is another") {
  test_memory memory(nullptr, 4096);
  arena a(memory);
  arena b(memory);
  CHECK(arena_allocator<int>(a) == arena_allocator<wide>(a));
  CHECK(arena_allocator<int>(a) != arena_allocator<int>(b));
  arena_std_vector<int> from({1, 2, 3}, a);
  const int* const at = from.data();
  arena_std_vector<int> to(b);
  to = std::move(from);
  CHECK(to.data() == at); // no element was copied
  CHECK(&to.get_allocator().memory() == &a);
  CHECK_EQ(b.used(), 0u);
  arena_std_vector<int> other({4}, b);
  swap(to, other);
  CHECK(&to.get_allocator().memory() == &b);
  CHECK_EQ(other.size(), 3u);
}
