// What strangers send gets its limits before the arena sees it: a count in a request, and the
// number of requests that are worked on at the same time.
#include <cstdio>
#include <optional>
#include <span>
#include <vtr/arena/arena_from.hpp>
#include <vtr/pools/buffer_pool.hpp>

using namespace vtr;

// guide: count
constexpr std::size_t most_lines = 100;

// Room for the lines of an order; none when there are too many of them.
std::optional<std::span<int>> order_lines(alloc::arena& notes, std::size_t count) {
  if (count > most_lines)
    return std::nullopt;
  return notes.make_array<int>(count);
}
// guide: end

// guide: pages
// Works on an order, when one of the kitchen's two pages is free for it.
bool take_order(buffer_pool& pages, std::size_t count) {
  if (pages.available() == 0)
    return false; // come back later
  auto notes = alloc::arena_from(pages, alloc::only);
  return order_lines(notes, count).has_value();
}
// guide: end

int main() {
  fixed_buffer_pool<4096, 2> pages; // 400 bytes of lines fit into a page
  for (const std::size_t count : {std::size_t{3}, std::size_t{20'000'000}})
    std::printf("an order of %zu lines: %s\n", count,
                take_order(pages, count) ? "taken" : "refused");
  const lease one = pages.try_acquire(), two = pages.try_acquire(); // two orders at work
  std::printf("a third order at the same time: %s\n", take_order(pages, 3) ? "taken" : "refused");
}
