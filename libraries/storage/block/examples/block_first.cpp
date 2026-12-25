// Ten rounds of a game, each of which saves the best score. The power goes during one of the
// writes, a thousand times, and then the game looks at what is left on the disk.
#include "scores.hpp"

#include <cstdio>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>

using disk_type = vtr::block::memory_device<>;
using save_function = vtr::task<void> (*)(disk_type&, std::uint32_t);

// `saved`: the last score that the game believes to be safe.
vtr::task<void> play(disk_type& disk, save_function save, std::uint32_t& saved) {
  try {
    for (std::uint32_t points = 100; points <= 1000; points += 100) {
      co_await save(disk, points);
      saved = points;
    }
  } catch (const vtr::io_failure&) { // the power is off
  }
}

vtr::task<void> look(disk_type& disk, scores::score& found) { found = co_await scores::load(disk); }

void run(disk_type& disk, vtr::task<void> work) {
  vtr::start_detached(std::move(work));
  while (disk.poll()) { // brings each answer of the disk to the task that waits for it
  }
}

void try_it(const char* name, save_function save) {
  int kept = 0, older = 0, none = 0;
  for (unsigned write = 1; write <= 10; ++write)
    for (unsigned seed = 0; seed < 100; ++seed) {
      std::vector<std::byte> media(16 * 512), cache(16 * 512), log(16 * 512);
      disk_type disk({}, media, cache, log); // 16 blocks, and a write cache as disks have
      run(disk, scores::prepare(disk));
      disk.cut_power_after_writes(write, {.seed = seed * 100 + write});

      std::uint32_t saved = 0;
      run(disk, play(disk, save, saved));
      disk.power_on();
      scores::score found;
      run(disk, look(disk, found));
      ++(found.points >= saved ? kept : found.points != 0 ? older : none);
    }
  std::printf("%-14s  the score is there %4d times, an older one %3d, none at all %3d\n", name,
              kept, older, none);
}

int main() {
  try_it("with flush", scores::save<disk_type>);
  try_it("without flush", scores::store<disk_type>);
}
