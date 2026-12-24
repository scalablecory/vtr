// Shows a directory or a file of a card, without mounting it in the system:
//   fat_card card.img            the names in its first directory
//   fat_card /dev/sdb /2026      those in another one, of the card in a reader
//   fat_card card.img /note.txt  what is in a file
// It only reads.
#include <cstddef>
#include <cstdio>
#include <exception>
#include <string>
#include <utility>
#include <vector>
#include <vtr/block/slice.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/fat/fat.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/partition/partition.hpp>
#include <vtr/uring/block.hpp>

namespace fat = vtr::fat;
namespace partition = vtr::partition;

using disk_type = vtr::io::legacy_block_device<vtr::uring::block_file>;

vtr::task<void> show_directory(auto& volume, fat::file directory) {
  fat::dir_cursor place = volume.list(directory);
  auto entry = co_await volume.next(place);
  for (; entry; entry = co_await volume.next(place))
    std::printf("%10u  %s%s\n", entry->size, std::string(entry->name_view()).c_str(),
                entry->is_dir() ? "/" : "");
  if (entry.error() != fat::error::not_found) // that is how the end looks
    std::printf("cannot read on: error %d\n", static_cast<int>(entry.error()));
}

vtr::task<void> show_file(auto& volume, fat::file file) {
  std::vector<std::byte> memory(16384);
  for (std::uint64_t at = 0; at < file.size;) {
    auto [count, bytes] = co_await volume.read(file, at, vtr::lease::borrow(memory));
    std::fwrite(bytes.bytes().data(), 1, bytes.size(), stdout);
    if (!count) {
      std::printf("\ncannot read on: error %d\n", static_cast<int>(count.error()));
      co_return;
    }
    at += *count;
  }
}

// guide: layers
// Looks for a FAT file system in a part of the disk, and shows what is at `path` in it.
vtr::task<bool> show(vtr::block::slice<disk_type> part, std::string path) {
  std::vector<std::byte> sectors(8 * part.geometry().block_size);
  fat::volume<vtr::block::slice<disk_type>> volume;
  const auto mounted = co_await volume.mount(part, sectors, {.read_only = true});
  if (!mounted && mounted.error() == fat::error::not_fat)
    co_return false;

  const auto found = mounted ? co_await volume.open(path, {.write = false})
                             : fat::result<fat::file>(std::unexpected(mounted.error()));
  if (!found)
    std::printf("%s: error %d\n", path.c_str(), static_cast<int>(found.error()));
  else if (found->is_dir())
    co_await show_directory(volume, *found);
  else
    co_await show_file(volume, *found);
  co_return true;
}

vtr::task<void> show_card(disk_type& disk, std::string path) {
  const vtr::io::block_geometry shape = disk.geometry();
  std::vector<std::byte> memory(shape.block_size);
  vtr::lease buffer = vtr::lease::borrow(memory);
  const auto table = co_await partition::read_table(disk, buffer);
  if (!table) {
    std::printf("the partition table: error %d\n", static_cast<int>(table.error()));
    co_return;
  }
  if (table->k == partition::kind::none && // no table: the disk is one file system
      co_await show({disk, 0, shape.block_count}, path))
    co_return;
  for (const partition::partition_info& part : table->partitions())
    if (co_await show({disk, part.first, part.count}, path))
      co_return;
  std::puts("no FAT file system on it");
}
// guide: end

int main(int argc, char** argv) try {
  if (argc < 2 || argc > 3) {
    std::puts("usage: fat_card CARD [PATH]");
    return 2;
  }
  vtr::uring::ring ring;
  if (!ring.init()) {
    std::puts("no io_uring");
    return 1;
  }
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  // guide: open
  disk_type disk{vtr::uring::block_file::open(ring, argv[1], {.read_only = true})};
  // guide: end
  vtr::exec::run(loop, show_card(disk, argc == 3 ? argv[2] : "/"), ring);
} catch (const std::exception& e) {
  std::printf("%s: %s\n", argv[1], e.what());
  return 1;
}
