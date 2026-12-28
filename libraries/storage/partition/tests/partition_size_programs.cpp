// The programs of the README's table of sizes (sizes.json): PART 0 has the disk alone, with a
// block written and read, 1 calls open(), 2 make_table() too, 3 repair() too, and with open()
// again 4 erase_whole_disk(), 5 make_table() that prepares its partitions, 6 read_table(disk)
// alone, 7 read_table() with a buffer of the program's. Nothing runs them.
#include <cstddef>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/block/read_write.hpp>
#include <vtr/block/simulated_disk.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/partition/disk.hpp>
#include <vtr/partition/partition.hpp>
#include <vtr/random/entropy.hpp>

namespace {

namespace partition = vtr::partition;
using device = vtr::block::simulated_disk;

#if PART > 0
struct first_block {
  std::span<std::byte> memory;
  vtr::task<void> operator()(vtr::block::slice<device>& part, std::string_view) const {
    co_await vtr::block::write(part, 0, memory);
  }
};

[[gnu::noinline]] vtr::task<int> use(device& disk, std::span<std::byte> memory,
                                     std::string_view name, vtr::random::entropy_ref chance) {
#if PART == 6
  const auto table = co_await partition::read_table(disk);
  co_return static_cast<int>(table.partitions().size());
#elif PART == 7
  vtr::lease page = vtr::block::take_pages(disk.geometry(), 512);
  const auto table = co_await partition::read_table(disk, page);
  co_return table ? static_cast<int>(table->partitions().size()) : 0;
#else
  [[maybe_unused]] const partition::new_partition parts[] = {{.name = name}};
#if PART == 2 || PART == 3
  co_await partition::make_table(disk, parts, chance);
#elif PART == 4
  co_await partition::erase_whole_disk(disk, parts, chance);
#elif PART == 5
  co_await partition::make_table(disk, parts, chance, first_block{memory});
#endif
#if PART == 3
  co_await partition::repair(disk);
#endif
  auto part = co_await partition::open(disk, name);
  co_await vtr::block::read(part, 0, memory);
  co_return static_cast<int>(part.geometry().block_count);
#endif
}
#endif

vtr::task<void> go(device& disk, std::span<std::byte> memory, std::string_view name,
                   vtr::random::entropy_ref chance, int& out) {
  try {
    co_await vtr::block::write(disk, 0, memory);
    co_await vtr::block::flush(disk);
    co_await vtr::block::read(disk, 0, memory);
#if PART > 0
    out = co_await use(disk, memory, name, chance);
#else
    out = static_cast<int>(name.size() + (chance.fill(memory) ? 1u : 0u));
#endif
  } catch (const vtr::failure&) {
    out = 9;
  }
}

} // namespace

int main(int argc, char** argv) {
  std::vector<std::byte> memory(512);
  vtr::random::seeded_source source(static_cast<unsigned>(argc));
  const vtr::random::entropy_ref chance(source);
  device disk({.blocks = 8192});
  int out = 0;
  (void)vtr::start_detached(go(disk, memory, argc > 1 ? argv[1] : "settings", chance, out));
  while (disk.poll()) {
  }
  return out == 77;
}
