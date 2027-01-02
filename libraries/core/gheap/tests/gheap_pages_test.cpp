// pages_in: an array as the pages of a heap. It passes the provider contract, joins what came
// back, and a heap over it serves the same load round after round.
#include <vtr/allocators/testing/provider_contract.hpp>
#include <vtr/gheap/heap_over.hpp>
#include <vtr/gheap/pages_in.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace vtr;

namespace {
constexpr std::size_t mib = std::size_t{1} << 20;
constexpr std::size_t run = 64 * 1024;

// `Count` whole runs wherever the array starts: Windows aligns none to more than 8 KiB.
template <std::size_t Count, std::size_t RunBytes>
constexpr std::size_t room_for = Count * RunBytes + RunBytes - 4096;

alignas(4096) std::byte memory[room_for<8, run>];
alignas(4096) std::byte board[room_for<32, 2 * mib>];
alignas(4096) std::byte small_board[room_for<8, 2 * mib>];
std::byte askew[4 * run]; // where the linker puts it
struct {
  std::byte one[2 * run];
  std::byte page[4096];
  std::byte other[2 * run];
} apart; // one of the two at least does not start with a run
using eight_runs = gheap::pages_in<memory, run>;

std::byte* first_run() { return memory + (-reinterpret_cast<std::uintptr_t>(memory) & (run - 1)); }

struct noise {
  static bool fill(std::span<std::byte> out) noexcept {
    std::memset(out.data(), 0x5a, out.size());
    return true;
  }
};
} // namespace

TEST_CASE("gheap pages: an array passes the provider contract") {
  eight_runs pages;
  const char* const failure = alloc::testing::provider_contract(pages).failure;
  if (failure != nullptr)
    std::printf("  %s\n", failure);
  CHECK(failure == nullptr);
}

TEST_CASE("gheap pages: neighbours that came back are one room again") {
  eight_runs pages;
  std::vector<std::span<std::byte>> each;
  for (std::size_t i = 0; i < 8; ++i) {
    const auto one = pages.allocate(run, run);
    REQUIRE(one.has_value());
    CHECK(one->data() == first_run() + i * run);
    each.push_back(*one);
  }
  CHECK(!pages.allocate(run, run).has_value());
  for (const std::size_t i : {5, 2, 3, 4})
    pages.deallocate(each[i], run);
  CHECK(!pages.allocate(5 * run, run).has_value());
  const auto row = pages.allocate(3 * run + 1, run); // takes four
  REQUIRE(row.has_value());
  CHECK(row->data() == first_run() + 2 * run);
  CHECK_EQ(row->size(), 3 * run + 1);
  CHECK(!pages.allocate(run, run).has_value());
  pages.deallocate(*row, run);
  CHECK(pages.allocate(4 * run, run).has_value());
}

TEST_CASE("gheap pages: small requests share a run, and one is aligned as asked") {
  eight_runs pages;
  const auto table = pages.allocate(4096, 4096);
  const auto other = pages.allocate(100, 8);
  REQUIRE(table.has_value() && other.has_value());
  CHECK(table->data() == first_run());
  CHECK(other->data() == first_run() + 4096);
  const auto wide = pages.allocate(run, 4 * run);
  REQUIRE(wide.has_value());
  CHECK_EQ(reinterpret_cast<std::uintptr_t>(wide->data()) % (4 * run), 0u);
  CHECK(!pages.allocate(run, 1024 * mib).has_value());
  // Past the shared run they take runs of their own, until there is none.
  int served = 0;
  while (served < 100 && pages.allocate(run / 2, 4096))
    ++served;
  CHECK_EQ(served, 1 + 6);
}

TEST_CASE("gheap pages: the ends of an array are cut to whole runs") {
  gheap::pages_in<askew, run> pages;
  const auto start = reinterpret_cast<std::uintptr_t>(askew);
  std::uintptr_t next = alloc::align_up(start, run);
  while (const auto one = pages.allocate(run, run)) {
    CHECK_EQ(reinterpret_cast<std::uintptr_t>(one->data()), next);
    next += run;
    REQUIRE(next <= start + sizeof askew);
  }
  CHECK(next + run > start + sizeof askew);
  // An array of two runs that starts off a run has one whole run: no heap.
  const auto refused = [](auto cut) {
    return testing::panics([&] {
      (void)cut.allocate(run, run);
      testing::exit_child(0);
    });
  };
  CHECK(refused(gheap::pages_in<apart.one, run>()) || refused(gheap::pages_in<apart.other, run>()));
}

TEST_CASE("gheap pages: memory that is not out is refused") {
  eight_runs pages;
  const auto one = pages.allocate(run, run);
  REQUIRE(one.has_value());
  const auto refused = [&](std::span<std::byte> what) {
    return testing::panics([&] {
      pages.deallocate(what, run);
      testing::exit_child(0);
    });
  };
  CHECK(refused(one->subspan(4096)));         // not where a run starts
  CHECK(refused({first_run() + run, run}));   // never given
  CHECK(refused({board + 2 * mib, 2 * mib})); // somebody else's
  pages.deallocate(*one, run);
  CHECK(refused(*one)); // twice
  REQUIRE(pages.allocate(8 * run, run).has_value());
  CHECK(refused({first_run(), 9 * run})); // more than there is
}

TEST_CASE("gheap pages: a heap in an array serves the same load round after round") {
  using heap = gheap::heap_over<gheap::pages_in<board>, noise>;
  for (int round = 0; round < 12; ++round) {
    std::vector<void*> pictures;
    std::size_t held = 0;
    for (std::uint64_t seed = 1; held < 40 * mib;) {
      seed = seed * 48271 % 2147483647;
      const std::size_t bytes = 1000 + seed % 300'000;
      void* const picture = heap::allocate(bytes);
      std::memset(picture, 1, bytes);
      pictures.push_back(picture);
      held += bytes;
    }
    for (void* const picture : pictures)
      heap::deallocate(picture);
  }
}

TEST_CASE("gheap pages: free memory that the heap keeps is given up before it says it has none") {
  using heap = gheap::heap_over<gheap::pages_in<small_board>, noise>;
  void* const one = heap::allocate(5 * mib);
  void* const two = heap::allocate(5 * mib);
  heap::deallocate(one);
  heap::deallocate(two);
  void* const large = heap::allocate(12 * mib);
  CHECK(testing::panics_saying("out of memory: general heap, 5242880 bytes", // now it is full
                               [] { (void)heap::allocate(5 * mib); }));
  heap::deallocate(large);
}
