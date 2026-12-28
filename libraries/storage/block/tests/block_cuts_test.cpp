// block::at_every_cut: a right program passes, and each kind of mistake that it promises to find is
// found: a flush that is missing at the end or in between, a write in place, an order that only
// holds when nothing overtakes.
#include "simple.hpp"

#include <vtr/block/at_every_cut.hpp>
#include <vtr/block/read_write.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>

using namespace vtr;
using namespace block_tests;
using block::at_every_cut;
using block::simulated_disk;

namespace {

constexpr std::size_t sector = 512, blocks = 4;
const std::vector<std::byte> old_image(blocks* sector, std::byte{0x17});
const std::vector<std::byte> new_image(blocks* sector, std::byte{0x42});
const std::vector<std::byte> zeros(sector);

// The flushes that a writer leaves out, to be found.
struct mistakes {
  bool no_first = false, no_middle = false, no_last = false;
};

task<void> install(simulated_disk& disk, mistakes skip) {
  co_await block::write(disk, 0, zeros);
  if (!skip.no_first)
    co_await block::flush(disk);
  co_await block::write(disk, 1, std::span(new_image).subspan(sector));
  if (!skip.no_middle)
    co_await block::flush(disk);
  co_await block::write(disk, 0, std::span(new_image).first(sector));
  if (!skip.no_last)
    co_await block::flush(disk);
}

// What the first block promises is there, and what was said to be done is.
task<bool> right(simulated_disk& disk, bool was_done) {
  std::vector<std::byte> now(blocks * sector);
  co_await block::read(disk, 0, now);
  const auto starts = [&](const std::vector<std::byte>& image) {
    return std::ranges::equal(std::span(now).first(sector), std::span(image).first(sector));
  };
  if (was_done || starts(new_image))
    co_return now == new_image;
  co_return !starts(old_image) || now == old_image;
}

block::cut_report try_with(mistakes skip) {
  return at_every_cut(
      old_image, [=](simulated_disk& disk) { return install(disk, skip); },
      [](simulated_disk& disk, bool was_done) { return right(disk, was_done); });
}

task<void> nothing(simulated_disk&) { co_return; }
task<bool> yes(simulated_disk&) { co_return true; }
task<bool> no(simulated_disk&) { co_return false; }

} // namespace

TEST_CASE("at_every_cut: a program that is right is right after every cut") {
  const auto seen = try_with({});
  CHECK(seen.ok());
  CHECK_EQ(seen.writes, 3u);
  CHECK_EQ(seen.cuts, 400u);
  CHECK_EQ(seen.wrong, 0u);
}

TEST_CASE("at_every_cut: each flush that is missing is found, and the cut can be had again") {
  for (const mistakes skip :
       {mistakes{.no_first = true}, mistakes{.no_middle = true}, mistakes{.no_last = true}}) {
    const auto seen = try_with(skip);
    CHECK(!seen.ok());
    REQUIRE(seen.wrong != 0);

    // The first wrong cut, by hand.
    simulated_disk disk(old_image);
    const auto [at_write, damage] = seen.first_wrong;
    if (at_write != 0)
      disk.cut_power_after_writes(at_write, damage);
    const bool was_done = run(disk, install(disk, skip)).good();
    CHECK_EQ(was_done, at_write == 0);
    if (was_done)
      disk.power_cut(damage);
    disk.power_on();
    bool fine = true;
    const auto look = [](simulated_disk& d, bool done, bool& out) -> task<void> {
      out = co_await right(d, done);
    };
    REQUIRE(run(disk, look(disk, was_done, fine)).good());
    CHECK(!fine);
  }
}

namespace {
task<void> in_place(simulated_disk& disk) {
  co_await block::write(disk, 0, new_image);
  co_await block::flush(disk);
}
task<bool> old_or_new(simulated_disk& disk) {
  std::vector<std::byte> now(blocks * sector);
  co_await block::read(disk, 0, now);
  co_return now == old_image || now == new_image;
}
task<void> one_block(simulated_disk& disk) {
  co_await block::write(disk, 0, std::span(new_image).first(sector));
  co_await block::flush(disk);
}
// Whether the first block is whole, old or new.
task<bool> one_or_the_other(simulated_disk& disk) {
  std::vector<std::byte> now(sector);
  co_await block::read(disk, 0, now);
  co_return std::ranges::equal(now, std::span(old_image).first(sector)) ||
      std::ranges::equal(now, std::span(new_image).first(sector));
}
} // namespace

TEST_CASE("at_every_cut: a write on its way is torn, between its blocks and within one") {
  CHECK(at_every_cut(old_image, in_place, old_or_new).wrong != 0);
  CHECK(at_every_cut(old_image, one_block, one_or_the_other).wrong != 0);
}

namespace {
// Three writes at the same time, and none of them safe before the power goes.
task<void> three(simulated_disk& disk) {
  for (std::uint64_t at = 0; at < 3; ++at)
    co_await block::write(disk, at, std::span(new_image).first(sector));
}
// Notes which of the three were there whole, and which not at all: one bit each.
task<bool> note(simulated_disk& disk, unsigned& seen) {
  std::vector<std::byte> now(3 * sector);
  co_await block::read(disk, 0, now);
  unsigned there = 0;
  for (std::size_t at = 0; at < 3; ++at) {
    const auto part = std::span(now).subspan(at * sector, sector);
    if (std::ranges::equal(part, std::span(new_image).first(sector)))
      there |= 1u << at;
    else if (!std::ranges::equal(part, std::span(old_image).first(sector)))
      co_return true; // torn
  }
  seen |= 1u << there;
  co_return true;
}
} // namespace

TEST_CASE("at_every_cut: unflushed writes are lost in every combination, not only the last ones") {
  unsigned seen = 0;
  const auto tried =
      at_every_cut(old_image, three, [&](simulated_disk& disk) { return note(disk, seen); });
  CHECK(tried.ok());
  CHECK_EQ(seen, 0xFFu); // all eight
}

namespace {
// Goes on when a write fails, and says at its end that all is well.
task<void> careless(simulated_disk& disk) {
  bool failed = false;
  try {
    co_await install(disk, {});
  } catch (const failure&) {
    failed = true;
  }
  (void)failed;
}
task<void> fails_itself(simulated_disk&) {
  raise<state_conflict>(errc::exists);
  co_return;
}
task<bool> look_fails(simulated_disk&) {
  raise<malformed_data>(errc::malformed);
  co_return true;
}
} // namespace

TEST_CASE("at_every_cut: a program that ends on a dead disk has not said that it was done") {
  CHECK(at_every_cut(old_image, careless, right).ok());
}

TEST_CASE("at_every_cut: what the program or the look throws by itself is thrown on") {
  bool threw = false;
  try {
    (void)at_every_cut(old_image, fails_itself, yes);
  } catch (const state_conflict& e) {
    threw = e.code() == errc::exists;
  }
  CHECK(threw);
  threw = false;
  try {
    (void)at_every_cut(old_image, one_block, look_fails);
  } catch (const malformed_data&) {
    threw = true;
  }
  CHECK(threw);
}

namespace {
// Two blocks, the first of which says that the second is there, with no flush between them.
task<void> hasty(simulated_disk& disk) {
  co_await block::write(disk, 0, std::span(new_image).first(sector));
  co_await block::write(disk, 1, std::span(new_image).first(sector));
  co_await block::flush(disk);
}
task<void> only_once(simulated_disk& disk, bool& did) {
  if (!did)
    co_await hasty(disk);
  did = true;
}
// Tries again for as long as it fails.
task<void> stubborn(simulated_disk& disk, unsigned& times) {
  for (bool done = false; !done;) {
    ++times;
    try {
      co_await one_block(disk);
      done = true;
    } catch (const failure&) {
      done = false;
    }
  }
}
// Whether each block can be read, or what can be is whole.
task<bool> readable(simulated_disk& disk, unsigned& unreadable) {
  std::vector<std::byte> now(sector);
  for (std::uint64_t at = 0; at < blocks; ++at) {
    try {
      co_await block::read(disk, at, now);
    } catch (const io_failure&) {
      ++unreadable;
      continue;
    }
    if (!std::ranges::equal(now, std::span(old_image).first(sector)) &&
        !std::ranges::equal(now, std::span(new_image).first(sector)))
      co_return false;
  }
  co_return true;
}
task<io::outcome<void>> returns_its_failure(simulated_disk&) { co_return io::outcome<void>{}; }
template <class F>
constexpr bool taken(F) {
  return block::detail::cut_program<F>;
}
} // namespace

TEST_CASE("at_every_cut: a program that writes less in a later run was not tried") {
  bool did = false;
  const auto seen = at_every_cut(
      old_image, [&](simulated_disk& disk) { return only_once(disk, did); }, yes, {.tries = 5});
  CHECK_EQ(seen.writes, 2u);
  CHECK_EQ(seen.wrong, 0u);
  CHECK_EQ(seen.missed, 10u); // both of the cuts within a write
  CHECK(!seen.ok());
  CHECK_EQ(try_with({}).missed, 0u);
}

TEST_CASE("at_every_cut: a program that goes on asking a dead disk is ended") {
  unsigned times = 0;
  const auto seen = at_every_cut(
      old_image, [&](simulated_disk& disk) { return stubborn(disk, times); }, yes, {.tries = 3});
  CHECK(seen.ok());
  CHECK(times > 100 && times < 10000);
  CHECK_EQ(seen.cuts, 6u);
}

TEST_CASE("at_every_cut: what a cut tears can be unreadable, with the rest of its sector") {
  const auto count = [](std::uint32_t sector_blocks) {
    unsigned unreadable = 0;
    const auto seen = at_every_cut(old_image, one_block,
                                   [&](simulated_disk& disk) { return readable(disk, unreadable); },
                                   {.unreadable_sector = sector_blocks});
    if (sector_blocks != 0)
      CHECK(seen.ok()); // nothing torn can be read
    return unreadable;
  };
  CHECK_EQ(count(0), 0u);
  const unsigned alone = count(1);
  CHECK(alone != 0);
  CHECK_EQ(count(4), 4 * alone);
}

TEST_CASE("at_every_cut: a program that returns its failure is refused, since nobody would look") {
  CHECK(taken(one_block));
  CHECK(!taken(returns_its_failure));
  CHECK(!taken(yes));
}

TEST_CASE("at_every_cut: a program that writes nothing was not tried, and tries are at least one") {
  const auto idle = at_every_cut(old_image, nothing, yes);
  CHECK(!idle.ok());
  CHECK_EQ(idle.wrong, 0u);
  const auto wrong = at_every_cut(old_image, one_block, no, {.tries = 1});
  CHECK_EQ(wrong.cuts, 2u);
  CHECK_EQ(wrong.wrong, 2u);
  bool threw = false;
  try {
    (void)at_every_cut(old_image, one_block, yes, {.tries = 0});
  } catch (const invalid_argument&) {
    threw = true;
  }
  CHECK(threw);
}
