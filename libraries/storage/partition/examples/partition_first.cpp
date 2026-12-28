// The door opens on three days, with a card that was blank on the first one. Then that first day
// is tried again, with a power cut at each of its writes to the card.
#include "door.hpp"

#include <cstddef>
#include <cstdio>
#include <vector>
#include <vtr/block/at_every_cut.hpp>
#include <vtr/exec/run.hpp>

vtr::task<std::uint32_t> start(vtr::io::block_device auto& card,
                               vtr::random::entropy_source auto& chance) {
  co_await door::make_partitions(card, chance);
  co_return co_await door::count_opening(card);
}

vtr::task<bool> opens_once(vtr::io::block_device auto& card,
                           vtr::random::entropy_source auto& chance) {
  const std::uint32_t opened = co_await start(card, chance);
  co_return opened == 1;
}

int main() {
  vtr::random::seeded_source chance(1);              // a real door: vtr::random::system_source
  vtr::block::simulated_disk card({.blocks = 8192}); // 4 MiB of zeros
  for (int day = 1; day <= 3; ++day)
    std::printf("openings so far: %u\n", vtr::exec::run(start(card, chance), card));

  const std::vector<std::byte> blank(4 << 20);
  const auto tried = vtr::block::at_every_cut(
      blank, [&](auto& disk) { return door::make_partitions(disk, chance); },
      [&](auto& disk) { return opens_once(disk, chance); }, {.tries = 3});
  std::printf("%d power cuts, and the next start was wrong after %d of them\n",
              static_cast<int>(tried.cuts), static_cast<int>(tried.wrong));
  return tried.ok() ? 0 : 1;
}
