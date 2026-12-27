// What the calls cost on a disk of 8 MiB: the memory of their coroutine frames, and the requests to
// the disk.
#include <cstddef>
#include <cstdio>
#include <vtr/allocators/testing/free_blocks.hpp>
#include <vtr/block/simulated_disk.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/partition/disk.hpp>

namespace partition = vtr::partition;
using vtr::alloc::testing::take_free_blocks;
using vtr::block::simulated_disk;

template <class T>
vtr::task<void> wait_for(vtr::task<T> work) {
  (void)co_await std::move(work);
}

template <class T>
void measure(const char* what, simulated_disk& disk, vtr::task<T> work) {
  const auto before = disk.stats();
  vtr::start_detached(wait_for(std::move(work)));
  while (disk.poll()) {
  }
  const auto after = disk.stats();
  std::printf("%-22s %6zu %7d %7d\n", what, take_free_blocks(),
              static_cast<int>(after.reads - before.reads),
              static_cast<int>(after.writes - before.writes));
}

int main() {
  constexpr partition::new_partition parts[] = {{.name = "settings", .bytes = 1 << 20},
                                                {.name = "log"}};
  vtr::random::seeded_source chance(1);
  simulated_disk disk({.blocks = 16384});
  std::puts("                     bytes of   reads  writes");
  std::puts("                       frames");
  take_free_blocks();
  measure("make_table, blank", disk, partition::make_table(disk, parts, chance));
  measure("make_table, there", disk, partition::make_table(disk, parts, chance));
  measure("repair, not needed", disk, partition::repair(disk));
  measure("open", disk, partition::open(disk, "settings"));
  measure("read_table", disk, partition::read_table(disk));
  measure("read_table<4>", disk, partition::read_table<4>(disk));
}
