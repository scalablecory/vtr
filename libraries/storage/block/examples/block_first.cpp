// A program writes a new system over the old one on a disk, and says "done". The power goes at
// each point of that, a hundred times each. Then we look at what the computer would start from.
#include "write_image.hpp"

#include <cstdio>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>

using disk_type = vtr::block::memory_device<>;

// Whether it came to its end.
vtr::task<bool> write(disk_type& disk, std::span<std::byte> image, flushes how) {
  try {
    co_await write_image(disk, image, how);
    co_return true;
  } catch (const vtr::io_failure&) { // the power is off
  }
  co_return false;
}

void try_it(const char* name, flushes how) {
  const std::vector<std::byte> old_one(8 * 512, std::byte{0x17});
  std::vector<std::byte> new_one(8 * 512, std::byte{0x42});
  int cuts = 0, half = 0, said = 0, gone = 0;
  for (unsigned seed = 0; seed < 100; ++seed)
    for (unsigned number = 1; number <= 10; ++number, ++cuts) { // it writes 9 times
      std::vector<std::byte> media = old_one, cache(8 * 512), log(16 * 512);
      disk_type disk({}, media, cache, log); // 8 blocks, and a write cache as disks have
      disk.cut_power_after_writes(number, {.seed = seed * 10 + number});
      const bool done = vtr::exec::run(write(disk, new_one, how), disk);
      if (done)
        disk.power_cut({.seed = seed}); // right after it said "done"
      disk.power_on();
      // From the first block on, so many blocks are the old system's, or the new one's.
      const std::uint64_t is_old = vtr::exec::run(same_blocks(disk, 0, old_one), disk);
      const std::uint64_t is_new = vtr::exec::run(same_blocks(disk, 0, new_one), disk);
      half += (is_old != 0 && is_old != 8) || (is_new != 0 && is_new != 8);
      said += done;
      gone += done && is_new != 8;
    }
  std::printf("%-14s %d power cuts; it starts, and half of it is missing: %3d\n"
              "               it said \"done\" %d times, and was not: %3d\n",
              name, cuts, half, said, gone);
}

int main() {
  try_it("with flush", flushes::yes);
  try_it("without flush", flushes::no);
}
