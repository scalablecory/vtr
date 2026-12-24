// Two limits for what strangers send: on the numbers in it, and on the memory for all of it.
#include <cstdio>
#include <span>
#include <vtr/arena/arena.hpp>
#include <vtr/pools/buffer_pool.hpp>

using namespace vtr;

// guide: count
constexpr std::size_t most_lines = 100;

// Room for the lines of an order. data() is nullptr: too many lines, or no memory.
std::span<int> order_lines(alloc::arena& notes, std::size_t count) {
  if (count > most_lines)
    return {};
  return notes.make_array<int>(count);
}
// guide: end

int main() {
  {
    alloc::arena_memory memory;
    alloc::arena notes(memory);
    for (const std::size_t count : {std::size_t{3}, std::size_t{20'000'000}})
      std::printf("an order of %zu lines: %s\n", count,
                  order_lines(notes, count).data() ? "taken" : "refused");
  }
  // guide: pages
  static vtr::fixed_buffer_pool<4096, 2> pages;
  alloc::arena_memory memory{
      .pages = &pages,
      .take = [](void*, std::size_t, std::size_t) noexcept -> void* { return nullptr; }};
  alloc::arena notes(memory);

  int pieces = 0;
  while (pieces < 100 && notes.allocate(1000) != nullptr)
    ++pieces;
  std::printf("%d pieces of 1000 bytes, and then no more\n", pieces);
  // guide: end
}
