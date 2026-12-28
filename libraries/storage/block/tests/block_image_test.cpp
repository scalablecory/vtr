// The guide's image writer (examples/write_image.hpp): when it returns the image is safe, half an
// image never has its first block, and after a failed flush only writing all of it again helps.
#include "../examples/write_image.hpp"

#include <vtr/block/at_every_cut.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/testing/testing.hpp>

#include <cstdint>
#include <exception>
#include <vector>

namespace {
using namespace vtr;
using block::simulated_disk;
using image = std::vector<std::byte>;
constexpr std::size_t blocks = 8;

task<void> attempt(task<void> work, bool& worked) {
  try {
    co_await std::move(work);
    worked = true;
  } catch (const std::exception&) { // as when the power goes
  }
}
bool run(simulated_disk& disk, task<void> work) {
  bool worked = false;
  start_detached(attempt(std::move(work), worked));
  while (disk.poll()) {
  }
  return worked;
}
task<void> count_same(simulated_disk& disk, std::span<const std::byte> bytes, std::uint64_t& out) {
  out = co_await same_blocks(disk, bytes);
}
std::uint64_t same(simulated_disk& disk, std::span<const std::byte> bytes) {
  std::uint64_t out = 0;
  REQUIRE(run(disk, count_same(disk, bytes, out)));
  return out;
}
task<bool> is_one_system(simulated_disk& disk, const image& before, const image& after,
                         bool was_done) {
  const std::uint64_t is_old = co_await same_blocks(disk, before);
  const std::uint64_t is_new = co_await same_blocks(disk, after);
  co_return (is_new == 0 || is_new == blocks) && (is_old == 0 || is_old == blocks) &&
      (!was_done || is_new == blocks);
}

const image old_one(blocks * 512, std::byte{0x17}), new_one(blocks * 512, std::byte{0x42});

} // namespace

TEST_CASE("block guide: an image is on the disk when the writer returns, and no half one starts") {
  const auto tried = block::at_every_cut(
      old_one, [](auto& disk) { return write_image(disk, new_one); },
      [](auto& disk, bool was_done) { return is_one_system(disk, old_one, new_one, was_done); },
      {.tries = 400});
  CHECK(tried.ok());
  CHECK_EQ(tried.writes, 3u);
  CHECK_EQ(tried.cuts, 1600u);
}

TEST_CASE(
    "block guide: after a failed flush a second flush does not help, and a second write does") {
  int lost[2] = {};
  for (const bool write_again : {false, true})
    for (unsigned seed = 0; seed < 50; ++seed) {
      simulated_disk disk({.blocks = 16, .how = {.seed = seed}});
      CHECK(run(disk, write_image(disk, new_one, flushes::no)));
      disk.fail_next(1);
      CHECK(!run(disk, block::flush(disk)));
      CHECK_EQ(same(disk, new_one), blocks); // it shows all of it, whatever it has lost
      CHECK(run(disk, write_again ? write_image(disk, new_one) : block::flush(disk)));
      disk.power_cut(block::lose_every_unflushed_write);
      disk.power_on();
      lost[write_again ? 1 : 0] += same(disk, new_one) != blocks;
    }
  CHECK(lost[0] > 25);
  CHECK_EQ(lost[1], 0);
}

TEST_CASE("block guide: an image that does not fit, or has a part of a block, writes nothing") {
  simulated_disk disk({.blocks = 16});
  CHECK(!run(disk, write_image(disk, image(17 * 512))));
  CHECK(!run(disk, write_image(disk, std::span(new_one).first(513))));
  CHECK(!run(disk, write_image(disk, std::span<const std::byte>())));
  CHECK_EQ(disk.stats().writes, 0u);
}
