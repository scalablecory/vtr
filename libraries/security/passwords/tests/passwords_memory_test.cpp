// What passwords::keeper takes from the page heap for a login.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>
#include <vtr/allocators/pages.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/passwords/keeper.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using crypto::weak_cost;
using passwords::keeper;

namespace {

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

// The most pages that callers of the page heap held, as seen between the slices of a login.
struct most_held {
  std::size_t pages = 0;
  int looks = 0;
  bool over = false;
};
task<void> watch(exec::executor& ex, most_held& held) {
  while (!held.over) {
    held.pages = std::max(held.pages, alloc::system_pages_gauge().held);
    ++held.looks;
    co_await ex.yield();
  }
}
task<bool> log_in(exec::executor& ex, keeper& of, const std::string& kept, most_held& held) {
  const auto answer = co_await of.check({.typed = "words", .kept = kept});
  held.over = true;
  co_await ex.yield(); // watch() ends
  co_await ex.yield();
  co_return bool(answer);
}

} // namespace

TEST_CASE("passwords: a keeper with memory for the largest line takes no more for it") {
  place at;
  constexpr weak_cost small{{.memory_kib = 256, .passes = 1}},
      large{{.memory_kib = 900, .passes = 1}}; // below half a chunk: the gauge counts such a run
  const std::string larger(crypto::keep_password("words", large, at.chance).view());
  std::vector<crypto::argon2_block> memory(large.cost.blocks());
  keeper passwords(at.ex, small, at.chance, memory);
  most_held held;
  at.ex.spawn(watch(at.ex, held));
  CHECK(exec::run(at.ex, log_in(at.ex, passwords, larger, held)));
  CHECK(held.looks > 1);
  // The run for the larger line has 225 pages; the frames' blocks are in a few.
  CHECK(held.pages < 100u);
}
