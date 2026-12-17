// The one arena (decision 0114), as a server uses it per request: an arena_memory made once
// over a pool of 4 KiB pages, an arena per request that takes typed entries and text, a
// run for a request larger than a page, a mark to drop a rejected step, and the release
// that gives everything back when the request ends.
#include <cstdio>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace {

struct field { // trivially destructible: an arena runs no destructor
  std::string_view name;
  std::string_view value;
};

} // namespace

int main() {
  static vtr::fixed_buffer_pool<4096, 8> pages; // the composition's arena pages
  vtr::alloc::arena_memory memory{.pages = &pages};

  for (int request = 0; request < 2; ++request) {
    vtr::alloc::arena arena(memory);
    std::span<field> fields = arena.make_array<field>(3);
    const auto host = arena.copy("example.test");
    if (fields.empty() || !host)
      return 1; // the memory refused: a server answers 503
    fields[0] = {"Host", *host};

    // A step that may be rejected: its allocations go back with a rewind.
    const vtr::alloc::arena::position before = arena.mark();
    (void)arena.allocate(200, 8);
    arena.rewind(before);

    // A request larger than a page's room is a run from the heap of its own size.
    if (arena.allocate(10000, 8) == nullptr)
      return 1;
    std::printf("request %d: %zu bytes used, %zu held, peak %zu, %u pages free\n", request,
                arena.used(), arena.held(), arena.peak(), pages.available());
  } // each arena gives its page and run back here
  std::printf("pages taken %zu given %zu, runs taken %zu given %zu\n", memory.stats.pages_taken,
              memory.stats.pages_given, memory.stats.runs_taken, memory.stats.runs_given);
  return memory.stats.pages_given == memory.stats.pages_taken ? 0 : 1;
}
