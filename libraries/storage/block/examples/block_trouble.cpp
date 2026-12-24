// What a program sees of a disk that breaks: a read that fails once, a bad block, a bit that
// changed, a disk that cannot be written, and one that does not answer.
#include "scores.hpp"

#include <cstdio>
#include <exception>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>

using disk_type = vtr::block::memory_device<>;

vtr::task<void> look(disk_type& disk) {
  try {
    const scores::score found = co_await scores::load(disk);
    std::printf("the score is %u\n", found.points);
  } catch (const vtr::failure& e) {
    std::printf("cannot look: %s\n", e.what());
  }
}
vtr::task<void> save(disk_type& disk, std::uint32_t points) {
  try {
    co_await scores::save(disk, points);
    std::printf("saved %u\n", points);
  } catch (const std::exception& e) {
    std::printf("not saved: %s\n", e.what());
  }
}

void run(disk_type& disk, vtr::task<void> work) {
  vtr::start_detached(std::move(work));
  while (disk.poll()) {
  }
}

int main() {
  std::vector<std::byte> media(16 * 512), cache(16 * 512), log(16 * 512);
  {
    disk_type disk({}, media, cache, log);
    run(disk, save(disk, 700)); // nobody has said that this disk is the game's
    run(disk, scores::prepare(disk));
    run(disk, save(disk, 700)); // the first save goes to block 1, the second to block 0
    run(disk, save(disk, 900));

    // guide: faults
    disk.fail_next(1); // the next request, whatever it is
    run(disk, look(disk));
    run(disk, look(disk));

    disk.fail_writes(1, 1); // from block 1 on, one block
    run(disk, save(disk, 1200));
    disk.fail_writes(0, 0); // none
    run(disk, look(disk));

    disk.flip_bit(0, 35); // in block 0, the newer one: bit 35 is in the points
    run(disk, look(disk));

    disk.stall = true;
    run(disk, look(disk));
    std::puts("(no answer)");
    disk.stall = false;
    while (disk.poll()) {
    }
    // guide: end
  }
  disk_type locked({.volatile_cache = false, .read_only = true}, media, {}, {});
  run(locked, save(locked, 1200));
}
