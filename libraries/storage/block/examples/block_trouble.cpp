// What a program sees of a disk that breaks: a read that fails once, a bad block, a bit that
// changed, a disk that does not answer, and one that cannot be written.
#include "write_image.hpp"

#include <cstdio>
#include <exception>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/coro/detached.hpp>

using disk_type = vtr::block::memory_device<>;

vtr::task<void> save(disk_type& disk, std::span<std::byte> image) {
  try {
    co_await write_image(disk, image);
    std::puts("written");
  } catch (const std::exception& e) {
    std::printf("not written: %s\n", e.what());
  }
}
vtr::task<void> look(disk_type& disk, std::span<const std::byte> image) {
  try {
    const std::uint64_t same = co_await same_blocks(disk, 0, image);
    if (same == image.size() / 512)
      std::puts("all as it should be");
    else
      std::printf("block %llu is not as it should be\n", static_cast<unsigned long long>(same));
  } catch (const std::exception& e) {
    std::printf("cannot look: %s\n", e.what());
  }
}

void run(disk_type& disk, vtr::task<void> work) {
  vtr::start_detached(std::move(work));
  while (disk.poll()) { // brings each answer of the disk to the task that waits for it
  }
}

int main() {
  std::vector<std::byte> media(16 * 512), cache(16 * 512), log(16 * 512);
  std::vector<std::byte> image(8 * 512, std::byte{0x42});
  {
    disk_type disk({}, media, cache, log);

    // guide: faults
    run(disk, save(disk, image));
    disk.fail_next(1); // the next request, whatever it is
    run(disk, look(disk, image));
    run(disk, look(disk, image));

    disk.fail_writes(5, 1); // from block 5 on, one block
    run(disk, save(disk, image));
    disk.fail_writes(0, 0); // none
    run(disk, look(disk, image));
    run(disk, save(disk, image));

    disk.flip_bit(3, 35); // in block 3
    run(disk, look(disk, image));

    disk.stall = true;
    run(disk, look(disk, image));
    std::puts("(no answer)");
    disk.stall = false;
    while (disk.poll()) {
    }
    // guide: end
  }
  disk_type locked({.volatile_cache = false, .read_only = true}, media, {}, {});
  run(locked, save(locked, image));
}
