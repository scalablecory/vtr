// The guide's image writer (examples/write_image.hpp): when it returns the image is safe, half an
// image never has its first block, and after a failed flush only writing all of it again helps.
#include "../examples/write_image.hpp"

#include <vtr/block/memory_device.hpp>
#include <vtr/block/testing/failed_flush.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/testing/testing.hpp>

#include <cstdint>
#include <exception>
#include <vector>

namespace {
using namespace vtr;
using disk_type = block::testing::failing_device<block::memory_device<>>;
constexpr std::size_t blocks = 8;

task<void> attempt(task<void> work, bool& worked) {
  try {
    co_await std::move(work);
    worked = true;
  } catch (const std::exception&) { // as when the power goes
  }
}
bool run(disk_type& disk, task<void> work) {
  bool worked = false;
  start_detached(attempt(std::move(work), worked));
  while (disk.poll()) {
  }
  return worked;
}
task<void> count_same(disk_type& disk, std::uint64_t from, std::span<const std::byte> bytes,
                      std::uint64_t& out) {
  out = co_await same_blocks(disk, from, bytes);
}
std::uint64_t same(disk_type& disk, std::uint64_t from, std::span<const std::byte> bytes) {
  std::uint64_t out = 0;
  REQUIRE(run(disk, count_same(disk, from, bytes, out)));
  return out;
}
task<void> flush_again(disk_type& disk) { (co_await disk.flush()).value(); }

struct bench {
  std::vector<std::byte> media = std::vector<std::byte>(16 * 512), cache = media, log = media;
  std::vector<std::byte> image = std::vector<std::byte>(blocks * 512, std::byte{0x42});
};
} // namespace

TEST_CASE("block guide: an image is on the disk when the writer returns, and no half one starts") {
  int cuts = 0;
  for (unsigned seed = 0; seed < 200; ++seed)
    for (unsigned cut = 1; cut <= blocks + 2; ++cut) {
      bench on;
      const std::vector<std::byte> old(blocks * 512, std::byte{0x17}); // another system
      std::ranges::copy(old, on.media.begin());
      disk_type disk({}, on.media, on.cache, on.log);
      disk.cut_power_after_writes(cut, {.seed = seed * 31ull + cut});
      const bool done = run(disk, write_image(disk, on.image));
      CHECK_EQ(done, cut > blocks + 1);
      if (done)
        disk.power_cut(block::lose_every_unflushed_write);
      disk.power_on();
      const std::uint64_t is_new = same(disk, 0, on.image), is_old = same(disk, 0, old);
      CHECK(is_new == 0 || is_new == blocks);
      CHECK(is_old == 0 || is_old == blocks);
      CHECK(!done || is_new == blocks);
      cuts += !done;
    }
  CHECK_EQ(cuts, 1800);
}

TEST_CASE(
    "block guide: after a failed flush a second flush does not help, and a second write does") {
  int lost[2] = {};
  for (const bool write_again : {false, true})
    for (unsigned seed = 0; seed < 50; ++seed) {
      bench on;
      disk_type disk({.seed = seed}, on.media, on.cache, on.log);
      CHECK(run(disk, write_image(disk, on.image, flushes::no)));
      disk.fail_flushes(true);
      CHECK(!run(disk, flush_again(disk)));
      disk.fail_flushes(false);
      CHECK_EQ(same(disk, 0, on.image), blocks); // it shows all of it, whatever it has lost
      CHECK(run(disk, write_again ? write_image(disk, on.image) : flush_again(disk)));
      disk.power_cut(block::lose_every_unflushed_write);
      disk.power_on();
      lost[write_again ? 1 : 0] += same(disk, 0, on.image) != blocks;
    }
  CHECK(lost[0] > 25);
  CHECK_EQ(lost[1], 0);
}

TEST_CASE("block guide: an image that does not fit, or has a part of a block, writes nothing") {
  bench on;
  disk_type disk({}, on.media, on.cache, on.log);
  std::vector<std::byte> large(17 * 512);
  CHECK(!run(disk, write_image(disk, large)));
  CHECK(!run(disk, write_image(disk, std::span(on.image).first(513))));
  CHECK(!run(disk, write_image(disk, std::span<std::byte>())));
  CHECK_EQ(disk.stats().writes, 0u);
}
