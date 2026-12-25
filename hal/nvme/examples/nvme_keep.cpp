// A game that remembers its best score on an NVMe drive that somebody has prepared for it, and
// writes nothing to another. The drives are register models, which keep their blocks while main
// starts the game anew.
#include "nvme_bench.hpp"
#include "save_block.hpp"

#include <algorithm>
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

// Ends a game: says the best score so far, and keeps this one if it is better. A block without the
// mark is somebody else's, also when it looks empty: nothing is written. `block` has the size of
// one block of the disk.
template <class Disk>
vtr::task<void> end_game(Disk& disk, std::span<std::byte> block, std::uint32_t points) {
  const auto got = co_await disk.read_blocks(place, 1, vtr::lease::borrow(block));
  if (!got.status)
    vtr::io::raise_failure(got.status.error());

  record kept;
  std::memcpy(&kept, block.data(), sizeof kept);
  if (kept.mark != record{}.mark) {
    std::puts("this drive is not prepared for the game, and stays as it is");
    co_return;
  }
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

// A program that has just started, on this drive.
bool start_and_play(drive& chip, std::uint32_t points) {
  bench<> on{.chip = chip};
  if (!on.start())
    return false;
  on.run(play(on, points));
  return true;
}

} // namespace

int main() {
  drive others; // somebody's drive, with something of theirs in the block
  const auto theirs = std::span(others.media()).subspan(place * 512, 512);
  std::ranges::fill(theirs, std::byte{0x77});
  if (!start_and_play(others, 4200))
    return 1;
  if (std::ranges::count(theirs, std::byte{0x77}) != 512)
    std::puts("it is damaged!");

  drive chip;
  const record none; // a person has written this into the block, to give it to the game
  std::memcpy(chip.media().data() + place * 512, &none, sizeof none);
  if (!start_and_play(chip, 4200) || !start_and_play(chip, 1700))
    return 1;
}
