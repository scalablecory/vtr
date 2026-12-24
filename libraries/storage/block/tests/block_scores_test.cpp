// The guide's score (examples/scores.hpp) on a disk that lost one in a failed flush and goes on
// showing it: what make_sure() is for.
#include "../examples/scores.hpp"

#include <vtr/block/memory_device.hpp>
#include <vtr/block/testing/failed_flush.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/testing/testing.hpp>

#include <cstdio>
#include <exception>
#include <vector>

namespace {
using namespace vtr;
using disk_type = block::testing::failing_device<block::memory_device<>>;

task<void> attempt(task<void> work, bool& worked) {
  try {
    co_await std::move(work);
    worked = true;
  } catch (const std::exception&) { // as when the power goes
  }
}
task<void> read_points(disk_type& disk, std::uint32_t& out) {
  out = (co_await scores::load(disk)).points;
}
bool run(disk_type& disk, task<void> work) {
  bool worked = false;
  start_detached(attempt(std::move(work), worked));
  while (disk.poll()) {
  }
  return worked;
}

// 700 is saved, 900 is not: its flush fails. The program goes on, and the power goes during its
// request number `cut` to write. Returns the points then on the disk, `ended` when it had fewer.
std::uint32_t after_a_failure(bool sure, unsigned cut, unsigned seed, bool& ended) {
  std::vector<std::byte> media(16 * 512), cache(16 * 512), log(16 * 512);
  disk_type disk({.seed = seed}, media, cache, log);
  REQUIRE(run(disk, scores::prepare(disk)));
  REQUIRE(run(disk, scores::save(disk, 700)));
  REQUIRE(run(disk, scores::store(disk, 900)));
  disk.fail_flushes(true);
  REQUIRE(!run(disk, scores::make_sure(disk)));
  disk.fail_flushes(false);
  disk.cut_power_after_writes(cut, {.seed = seed * 31ull + cut, .keep = false, .lose = false});
  if (!sure || run(disk, scores::make_sure(disk)))
    (void)run(disk, scores::save(disk, 1200));
  ended = disk.powered();
  disk.power_cut(block::lose_every_unflushed_write);
  disk.power_on();
  std::uint32_t points = 0;
  REQUIRE(run(disk, read_points(disk, points)));
  return points;
}
} // namespace

TEST_CASE("block guide: blocks without a score are not written before prepare() makes them ours") {
  std::vector<std::byte> media(16 * 512, std::byte{0x5a}), cache(16 * 512), log(16 * 512);
  disk_type disk({}, media, cache, log);
  CHECK(!run(disk, scores::save(disk, 700)));
  CHECK(run(disk, scores::make_sure(disk)));
  CHECK_EQ(disk.stats().writes, 0u);

  REQUIRE(run(disk, scores::prepare(disk)));
  disk.power_cut(block::lose_every_unflushed_write);
  disk.power_on();
  CHECK(run(disk, scores::save(disk, 700)));
  std::uint32_t points = 0;
  CHECK(run(disk, read_points(disk, points)));
  CHECK_EQ(points, 700u);
}

TEST_CASE(
    "block guide: after a failed flush, make_sure() keeps the next save from costing the last "
    "good score") {
  for (const bool sure : {false, true}) {
    int lost = 0; // a score is 12 bytes of 512, so most torn writes spare it
    for (unsigned seed = 0; seed < 4000; ++seed) {
      bool ended = false;
      for (unsigned cut = 1; !ended; ++cut) {
        const std::uint32_t points = after_a_failure(sure, cut, seed, ended);
        lost += points < 700;
        CHECK(!ended || points == 1200);
      }
    }
    std::printf("%s make_sure: the last good score was lost %d times\n", sure ? "with" : "without",
                lost);
    CHECK_EQ(lost != 0, !sure);
  }
}
