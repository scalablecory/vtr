// passwords::keeper when the machine has not the memory of a run: it says so when it is made, and
// not at a login. This program's pages come from the test, which can refuse them.
#include <cstddef>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/testing/refusing_pages.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/passwords/keeper.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using crypto::argon2_cost;
using crypto::weak_cost;
using passwords::keeper;

namespace {

constexpr weak_cost weak{{.memory_kib = 1024, .passes = 1}};

struct counting_source {
  std::uint8_t next = 1;
  bool fill(std::span<std::byte> out) noexcept {
    for (std::byte& b : out)
      b = std::byte{next++};
    return true;
  }
};

struct place {
  sim::world world{1};
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  counting_source chance;
};

} // namespace

TEST_CASE("passwords: without the memory of a run there is no keeper") {
  place at;
  alloc::testing::no_more_pages = true;
  bool refused = false;
  try {
    keeper(at.ex, weak, at.chance);
  } catch (const std::bad_alloc&) {
    refused = true;
  }
  alloc::testing::no_more_pages = false;
  CHECK(refused);
}

TEST_CASE("passwords: a line that needs memory that is not there fails its login alone") {
  place at;
  // The larger one is more than half a chunk of the page heap, so it is asked of the source. This
  // test's source gives nothing that lies better than at a chunk, so it is no more than one.
  constexpr weak_cost small{{.memory_kib = 256, .passes = 1}},
      one_chunk{{.memory_kib = 1900, .passes = 1}};
  const std::string line(crypto::keep_password("words", small, at.chance).view());
  const std::string larger(crypto::keep_password("words", one_chunk, at.chance).view());
  keeper passwords(at.ex, small, at.chance);
  const auto login = [](keeper& of, const std::string& kept) -> task<char> {
    try {
      const auto answer = co_await of.check({.typed = "words", .kept = kept});
      co_return answer ? 'y' : 'n';
    } catch (const std::bad_alloc&) {
      co_return 'm';
    }
  };
  // The frames are there before the memory goes.
  auto first = login(passwords, larger);
  auto second = login(passwords, line);
  auto third = login(passwords, larger);
  alloc::testing::no_more_pages = true;
  const char refused = exec::run(at.ex, std::move(first));
  const char served = exec::run(at.ex, std::move(second));
  alloc::testing::no_more_pages = false;
  CHECK_EQ(refused, 'm');
  CHECK_EQ(served, 'y');
  CHECK_EQ(passwords.waiting(), 0u);
  CHECK_EQ(exec::run(at.ex, std::move(third)), 'y');
}

TEST_CASE("passwords: a keeper with memory for the largest line takes no more for it") {
  place at;
  constexpr weak_cost small{{.memory_kib = 256, .passes = 1}},
      one_chunk{{.memory_kib = 1900, .passes = 1}};
  const std::string larger(crypto::keep_password("words", one_chunk, at.chance).view());
  std::vector<crypto::argon2_block> memory(one_chunk.cost.blocks());
  keeper passwords(at.ex, small, at.chance, memory);
  auto check = passwords.check({.typed = "words", .kept = larger});
  alloc::testing::no_more_pages = true;
  const bool right = bool(exec::run(at.ex, std::move(check)));
  alloc::testing::no_more_pages = false;
  CHECK(right);
}
