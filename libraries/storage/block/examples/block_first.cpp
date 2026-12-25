// A program writes a system to a disk and says "done". The power goes at each point of that, a
// hundred times each, and then the computer looks whether it can start from the disk.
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
  std::vector<std::byte> image(8 * 512, std::byte{0x42});
  int half = 0, said = 0, gone = 0, rounds = 0;
  for (unsigned seed = 0; seed < 100; ++seed)
    for (unsigned number = 1; number <= 9; ++number, ++rounds) { // it writes 8 times
      std::vector<std::byte> media(16 * 512), cache(16 * 512), log(16 * 512);
      disk_type disk({}, media, cache, log); // 16 blocks, and a write cache as disks have
      disk.cut_power_after_writes(number, {.seed = seed * 10 + number});
      const bool done = vtr::exec::run(write(disk, image, how), disk);
      if (done)
        disk.power_cut({.seed = seed}); // right after it said "done"
      disk.power_on();
      const std::uint64_t first = vtr::exec::run(same_blocks(disk, 0, image), disk);
      const std::uint64_t rest =
          vtr::exec::run(same_blocks(disk, 1, std::span<const std::byte>(image).subspan(512)), disk);
      half += first != 0 && rest != 7; // it says that it can start, and cannot
      said += done;
      gone += done && (first == 0 || rest != 7);
    }
  std::printf("%-14s it said \"done\" %d times and was not %3d times; after %d cuts,\n"
              "               half a system pretended to be a whole one %2d times\n",
              name, said, gone, rounds, half);
}

int main() {
  try_it("with flush", flushes::yes);
  try_it("without flush", flushes::no);
}
