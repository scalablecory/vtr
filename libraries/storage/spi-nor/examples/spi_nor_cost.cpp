// What each operation on a flash chip costs: the memory of its coroutine frames, and the time
// that it takes on a chip as fast as Winbond's data sheet says.
#include "bench.hpp"

#include <cstddef>
#include <cstdio>
#include <utility>
#include <vector>
#include <vtr/allocators/pool.hpp>

namespace buckets = vtr::alloc::buckets;
using vtr::alloc::default_pool;

// Empties the free lists of the default pool, and returns the bytes that were in them. After
// a task those are the blocks it used, at most so many at once.
std::size_t take_free_blocks() {
  std::size_t bytes = 0;
  for (std::size_t bucket = 0; bucket < buckets::count; ++bucket)
    for (;;) {
      const auto made = default_pool::stats().carved;
      if (default_pool::allocate(buckets::size(bucket)) == nullptr ||
          default_pool::stats().carved != made) // a new block: the list was empty
        break;
      bytes += buckets::size(bucket);
    }
  return bytes;
}

vtr::task<void> nothing() { co_return; }
vtr::task<void> open(bench::chip_type& chip) {
  const auto done = co_await chip.open();
  done.value();
}
vtr::task<void> erase(bench::chip_type& chip) {
  const auto done = co_await chip.erase(0, 4096);
  done.value();
}
vtr::task<void> program(bench::chip_type& chip, vtr::lease bytes) {
  const auto done = co_await chip.program(0, std::move(bytes));
  done.status.value();
}
vtr::task<void> read(bench::chip_type& chip, vtr::lease into) {
  const auto done = co_await chip.read(0, 4096, std::move(into));
  done.status.value();
}

int main() {
  bench on;
  bench::chip_type chip(on.loop, on.line, on.buffers);
  std::vector<std::byte> memory(4096);
  const auto measure = [&](const char* what, vtr::task<void> work) {
    const vtr::time::instant before = on.world.now();
    on.run(std::move(work));
    std::printf("%-16s %6zu %9lld\n", what, take_free_blocks(),
                static_cast<long long>((on.world.now() - before).ns / 1000));
  };
  vtr::lease data = vtr::lease::borrow(memory);
  data.commit(4096);

  // The first open also makes the driver's buffer, which does not come from this pool.
  std::puts("                 bytes of  microseconds");
  std::puts("                 frames");
  take_free_blocks();
  measure("nothing", nothing());
  measure("open", open(chip));
  measure("erase 4 KiB", erase(chip));
  measure("program 4 KiB", program(chip, std::move(data)));
  measure("read 4 KiB", read(chip, vtr::lease::borrow(memory)));
  std::printf("the driver: %zu bytes, and a buffer of %zu for each operation under way\n",
              sizeof(bench::chip_type), std::size_t{vtr::spi_nor::whole_page_buffer});
}
