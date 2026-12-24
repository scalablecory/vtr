// A game that remembers its best score on an NVMe drive. The drive is a register model, which keeps
// its blocks while main starts the game twice.
#include "nvme_bench.hpp"
#include "save_block.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <vtr/core/failure.hpp>

namespace {

// guide: keep
// The block that belongs to the game, and what is in it. The mark is how the game knows its own.
constexpr std::uint64_t place = 40;
struct record {
  std::array<char, 8> mark{'m', 'y', ' ', 'g', 'a', 'm', 'e', '1'};
  std::uint32_t best = 0;
};

// Ends a game: says the best score so far, and keeps this one if it is better. `block` has the size
// of one block of the disk.
template <class Disk>
vtr::task<void> end_game(Disk& disk, std::span<std::byte> block, std::uint32_t points) {
  const auto got = co_await disk.read_blocks(place, 1, vtr::lease::borrow(block));
  if (!got.status)
    vtr::io::raise_failure(got.status.error());

  record kept;
  std::memcpy(&kept, block.data(), sizeof kept);
  if (kept.mark != record{}.mark)
    kept = record{}; // the first game on this drive
  std::printf("the best was %u, now %u\n", kept.best, points);
  if (points <= kept.best)
    co_return;

  kept.best = points;
  std::memcpy(block.data(), &kept, sizeof kept);
  co_await save(disk, place, block);
  std::puts("a new best, and it is safe");
}
// guide: end

vtr::task<void> play(bench<>& on, std::uint32_t points) {
  alignas(4) static std::array<std::byte, 512> block;
  try {
    co_await end_game(on.disk, block, points);
  } catch (const vtr::failure& failed) {
    std::printf("the drive fails: %s\n", failed.what());
  }
}

} // namespace

int main() {
  drive chip; // 1 MB of zeros
  for (const std::uint32_t points : {4200, 1700}) {
    bench<> on{.chip = chip}; // each time a program that has just started
    if (!on.start())
      return 1;
    on.run(play(on, points));
  }
}
