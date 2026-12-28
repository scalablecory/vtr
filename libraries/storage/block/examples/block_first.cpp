// A program writes a new system over the old one on a disk. The power goes at each point of that, a
// hundred times each, and once more right after its end. Then we look at what the computer would
// start from.
#include "write_image.hpp"

#include <cstdio>
#include <vtr/block/at_every_cut.hpp>

using bytes = std::span<const std::byte>;

// Right is the old system, the new one, or none that starts. After the program's end it is the new
// one.
vtr::task<bool> is_right(vtr::io::block_device auto& disk, bytes old_one, bytes new_one,
                         bool was_done) {
  const std::uint64_t is_old = co_await same_blocks(disk, old_one);
  const std::uint64_t is_new = co_await same_blocks(disk, new_one);
  if (was_done)
    co_return is_new == 8;
  co_return (is_old == 0 || is_old == 8) && (is_new == 0 || is_new == 8);
}

void try_it(const char* name, flushes how) {
  const std::vector<std::byte> old_one(8 * 512, std::byte{0x17}), new_one(8 * 512, std::byte{0x42});
  const auto tried = vtr::block::at_every_cut(
      old_one, [&](auto& disk) { return write_image(disk, new_one, how); },
      [&](auto& disk, bool was_done) { return is_right(disk, old_one, new_one, was_done); });
  std::printf("%-14s %llu power cuts, and the disk was wrong after %llu of them\n", name,
              static_cast<unsigned long long>(tried.cuts),
              static_cast<unsigned long long>(tried.wrong));
}

int main() {
  try_it("with flush", flushes::yes);
  try_it("without flush", flushes::no);
}
