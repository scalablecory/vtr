// Two limits for what strangers send: on the numbers in it, and on the memory for all of it.
#include <cstdio>
#include <vtr/arena/arena_from.hpp>
#include <vtr/pools/buffer_pool.hpp>

using namespace vtr;

// guide: count
constexpr std::size_t most_lines = 100;

// Room for the lines of an order. `if (!lines)`: too many of them, or no memory.
alloc::arena_array<int> order_lines(alloc::arena& notes, std::size_t count) {
  if (count > most_lines)
    return {};
  return notes.make_array<int>(count);
}
// guide: end

int main() {
  {
    auto notes = alloc::arena_from(alloc::default_heap);
    for (const std::size_t count : {std::size_t{3}, std::size_t{20'000'000}})
      std::printf("an order of %zu lines: %s\n", count,
                  order_lines(notes, count) ? "taken" : "refused");
  }
  // guide: pages
  static vtr::fixed_buffer_pool<4096, 2> pages;
  auto notes = alloc::arena_from(pages, alloc::only);

  int pieces = 0;
  while (pieces < 100 && notes.allocate(1000) != nullptr)
    ++pieces;
  std::printf("%d pieces of 1000 bytes, and then no more\n", pieces);
  // guide: end
}
