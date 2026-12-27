// make_table() on a drive that cannot read a sector which a power cut has torn until it is written
// again, and what the program puts into a new partition before anybody finds it.
#include "disk_kit.hpp"

#include <vtr/block/at_every_cut.hpp>
#include <vtr/block/read_write.hpp>
#include <vtr/testing/testing.hpp>

using namespace disk_tests;
using partition::disk_error;

namespace {

constexpr std::string_view ready = "ready for ", saved = "the door's settings";

task<void> write_text(auto& part, std::uint64_t at, std::string_view text) {
  image block(part.geometry().block_size);
  put(block, 0, text);
  co_await block::write(part, at, block);
}
task<bool> has_text(auto& part, std::uint64_t at, std::string_view text) {
  image block(part.geometry().block_size), wanted(block.size());
  co_await block::read(part, at, block);
  put(wanted, 0, text);
  co_return block == wanted;
}
// What a program writes into each new partition: a text with its name.
task<void> make_ready(auto& part, std::string_view name) {
  co_await write_text(part, 0, std::string(ready) + std::string(name));
}
constexpr auto preparer = [](auto& part, std::string_view name) { return make_ready(part, name); };

task<void> prepared(simulated_disk& disk, random::entropy_ref chance) {
  return partition::make_table(disk, only_settings, chance, preparer);
}
// The settings are there, prepared; with `also_saved`, with what was saved in them.
task<void> look(simulated_disk& disk, bool also_saved, bool& out) {
  auto settings = co_await partition::open(disk, "settings");
  const bool first = co_await has_text(settings, 0, "ready for settings");
  const bool second = !also_saved || co_await has_text(settings, 1, saved);
  out = first && second;
}
bool is_right(simulated_disk& disk, bool also_saved = false) {
  bool right = false;
  return is_whole(disk) && run(disk, look(disk, also_saved, right)).good() && right;
}

// Runs `work` and cuts the power within its write number `at`. False when it did not come to that.
bool cut_within(simulated_disk& disk, std::uint64_t at, std::uint64_t seed, auto work) {
  const std::uint64_t before = disk.stats().power_cuts;
  disk.cut_power_after_writes(at, {.seed = seed});
  (void)run(disk, work(disk));
  disk.power_on();
  return disk.stats().power_cuts != before;
}

bool can_read(simulated_disk& disk, std::uint64_t block) {
  image out(disk.geometry().block_size);
  return run(disk, block::read(disk, block, out)).good();
}
// Tears `block`, so that its sector cannot be read. What it holds stays the same.
void make_unreadable(simulated_disk& disk, std::uint64_t block) {
  const std::size_t size = disk.geometry().block_size;
  const image same = [&] {
    const auto there = disk.visible().subspan(static_cast<std::size_t>(block) * size, size);
    return image(there.begin(), there.end());
  }();
  for (std::uint64_t seed = 0; can_read(disk, block); ++seed)
    (void)cut_within(disk, 1, seed, [&](auto& on) { return block::write(on, block, same); });
}

struct drive_kind {
  std::uint32_t block_size, sector_blocks; // of a sector; 0: a torn one can be read
};
// Under a sanitizer the one that has the most to lose, or the test takes over a minute.
#if defined(__SANITIZE_ADDRESS__)
#define PARTITION_TESTS_FEW 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define PARTITION_TESTS_FEW 1
#endif
#endif
#ifdef PARTITION_TESTS_FEW
constexpr drive_kind drives[] = {{512, 8}};
#else
constexpr drive_kind drives[] = {{512, 0}, {512, 1}, {512, 8}, {4096, 1}};
#endif

// The first run is cut within each of its writes, and the next one within each of its own, on the
// same disk, which remembers what it cannot read. The third finishes, and `after` says yes.
struct tried {
  unsigned cuts = 0, wrong = 0, unreadable = 0;
};
tried cut_twice(const image& on, drive_kind kind, std::uint64_t seed, auto start, auto work,
                auto after) {
  tried out;
  for (std::uint64_t first = 1;; ++first)
    for (std::uint64_t second = 1;; ++second) {
      simulated_disk disk(on, {.block_size = kind.block_size});
      if (kind.sector_blocks != 0)
        disk.torn_blocks_fail(kind.sector_blocks);
      start(disk);
      if (!cut_within(disk, first, seed + first, work))
        return out;
      out.unreadable += !can_read(disk, 0);
      const bool again = cut_within(disk, second, seed + 100 * first + second, work);
      ++out.cuts;
      if (!run(disk, work(disk)).good() || !after(disk))
        ++out.wrong;
      if (!again)
        break;
    }
}

} // namespace

TEST_CASE("make_table: two cuts on a drive that cannot read what they tore, and the third call "
          "finishes") {
  random::seeded_source source(6);
  const random::entropy_ref chance(source);
  const auto work = [&](simulated_disk& disk) { return prepared(disk, chance); };
  std::uint64_t seed = 0;
  for (const drive_kind kind : drives) {
    unsigned unreadable = 0;
    for (const image& on : new_disks()) {
      const tried seen = cut_twice(
          on, kind, seed += 100000, [](auto&) {}, work, [](auto& disk) { return is_right(disk); });
      CHECK(seen.cuts > 60);
      CHECK_EQ(seen.wrong, 0u);
      unreadable += seen.unreadable;
    }
    CHECK((unreadable != 0) == (kind.sector_blocks != 0));
  }
}

TEST_CASE("make_table: a table whose first sector has gone bad is whole again, and its partitions "
          "are as they were, after two cuts too") {
  simulated_disk whole(image(small_disk, std::byte{0}));
  random::seeded_source source(7);
  const random::entropy_ref chance(source);
  REQUIRE(run(whole, prepared(whole, chance)).good());
  {
    auto settings = run(whole, partition::open(whole, "settings"));
    REQUIRE(settings.good());
    REQUIRE(run(whole, write_text(*settings.value, 1, saved)).good());
  }
  REQUIRE(is_right(whole, true));
  const image finished = bytes_of(whole);
  const auto work = [&](simulated_disk& disk) { return prepared(disk, chance); };
  for (const std::uint32_t sector_blocks : {1u, 8u})
    for (const std::uint64_t seed : {1u, 2u, 3u}) {
      const tried seen = cut_twice(
          finished, {512, sector_blocks}, seed * 100000,
          [](auto& disk) { make_unreadable(disk, 0); }, work,
          [&](auto& disk) { return is_right(disk, true) && bytes_of(disk) == finished; });
      CHECK(seen.cuts > 10);
      CHECK_EQ(seen.wrong, 0u);
    }
}

namespace {
// Small disks whose format was begun: the whole mark is in block 0, and something is left behind.
std::vector<image> marked_disks() {
  const std::string_view head = "\xeb\x58\x90MSDOS5.0";
  image old_volume(small_disk);
  partition::put_format_mark(std::span(old_volume).first(512));
  image start_program = old_volume;
  for (std::size_t at = 8192; at < 40000; ++at)
    start_program[at] = static_cast<std::byte>(at * 7 + 1);
  put(old_volume, 0, head);
  put(old_volume, mib + 300, "left of the old volume");
  // A table of another program, whose second copy is still whole.
  constexpr partition::new_partition photos[] = {{.name = "photos"}};
  simulated_disk disk(image(small_disk, std::byte{0}));
  REQUIRE(make(disk, photos).good());
  image old_table = bytes_of(disk);
  std::ranges::copy(std::span(old_volume).first(512), old_table.begin());
  return {std::move(old_volume), std::move(start_program), std::move(old_table)};
}
} // namespace

TEST_CASE(
    "make_table: two cuts on a disk that was not blank when a format of it was begun, and the "
    "third call finishes") {
  random::seeded_source source(10);
  const random::entropy_ref chance(source);
  const auto work = [&](simulated_disk& disk) { return prepared(disk, chance); };
  std::uint64_t seed = 0;
  for (const drive_kind kind : drives)
    for (const image& on : marked_disks()) {
      const tried seen = cut_twice(
          on, kind, seed += 100000, [](auto&) {}, work, [](auto& disk) { return is_right(disk); });
      CHECK(seen.cuts > 60);
      CHECK_EQ(seen.wrong, 0u);
    }
}

TEST_CASE("make_table: a card that has another table since is refused, also when its first block "
          "cannot be read") {
  // The second copy of the first table is still there, behind the image that was written since.
  image card = made(512, 16);
  std::ranges::fill(std::span(card).first(mib), std::byte{0});
  const partition::mbr_entry photos{.type = 0x0c, .first = 8192, .count = 16384};
  REQUIRE(partition::build_mbr(std::span(card).first(512), {&photos, 1}, 1, card.size() / 512));
  put(card, 4 * mib, "a photo");
  for (std::uint32_t failed = 0; failed <= 4; ++failed) {
    simulated_disk disk(card);
    disk.fail_next(failed); // a loose contact
    const auto ended = make(disk);
    CHECK(ended.kind == thrown::state_conflict || ended.threw(disk_error::start_unreadable));
    CHECK_EQ(disk.stats().writes, 0u);
  }
  simulated_disk worn(card);
  worn.fail_reads(0, 1); // and one that is bad for good
  CHECK(make(worn).threw(disk_error::start_unreadable));
  CHECK_EQ(worn.stats().writes, 0u);
  // Something in block 0 alone, which nothing else on the disk speaks of.
  image program = blank();
  put(program, 0, "a start program");
  for (std::uint32_t failed = 0; failed <= 2; ++failed) {
    simulated_disk disk(program);
    disk.fail_next(failed);
    CHECK(make(disk).threw(disk_error::has_data));
    CHECK_EQ(disk.stats().writes, 0u);
  }
}

TEST_CASE("make_table: a blank disk whose first sector cannot be read gets its table") {
  for (const std::uint32_t sector_blocks : {1u, 8u}) {
    simulated_disk disk(blank());
    disk.torn_blocks_fail(sector_blocks);
    make_unreadable(disk, 0);
    CHECK_EQ(can_read(disk, 7), sector_blocks == 1);
    REQUIRE(make(disk).good());
    CHECK(is_whole(disk));
  }
}

TEST_CASE("make_table: a first sector that cannot be read permits nothing where there is more") {
  const auto refused = [](const image& on, std::span<const partition::new_partition> parts = door) {
    simulated_disk disk(on);
    disk.fail_reads(0, 1);
    const auto ended = make(disk, parts);
    CHECK_EQ(disk.stats().writes, 0u);
    return ended;
  };
  // A volume, or a table of the old kind whose first partition is not blank.
  image photos = blank();
  put(photos, mib, "a photo");
  CHECK(refused(photos).threw(disk_error::start_unreadable));
  // The same with a second copy that is not whole.
  image torn = made();
  put(torn, torn.size() - 512 + 60, "xx");
  CHECK(refused(torn).threw(disk_error::start_unreadable));
  // A table of our own, and not this one.
  constexpr partition::new_partition larger[] = {{.name = "settings", .bytes = 2 * mib},
                                                 {.name = "log"}};
  CHECK(refused(made(), larger).threw(disk_error::other_sizes));
  // Another block than the first, which may hold anything.
  simulated_disk other(blank());
  other.fail_reads(9, 1);
  CHECK(make(other).kind == thrown::io_failure);
  CHECK_EQ(other.stats().writes, 0u);
  // The same behind a first sector that cannot be read either.
  simulated_disk more(blank());
  more.fail_reads(0, 10);
  CHECK(make(more).kind == thrown::io_failure);
  CHECK_EQ(more.stats().writes, 0u);
  // A marked disk that does not answer has no torn blocks.
  image marked = blank();
  partition::put_format_mark(std::span(marked).first(512));
  silent_disk silent(marked);
  silent.first = 1;
  silent.end = marked.size() / 512;
  random::seeded_source chance(1);
  const auto ended = run(silent, partition::make_table(silent, door, chance));
  CHECK(ended.kind == thrown::io_failure && ended.code == errc::timed_out);
  CHECK_EQ(silent.stats().writes, 0u);
}

TEST_CASE(
    "make_table: what the program writes into a partition is there with the table, or neither "
    "is") {
  random::seeded_source source(8);
  const random::entropy_ref chance(source);
  // Without a second call: whoever finds the partition finds it prepared.
  const auto tried = block::at_every_cut(
      new_disks()[1], [&](auto& disk) { return prepared(disk, chance); },
      [](simulated_disk& disk, bool was_done) -> task<bool> {
        const auto found = co_await partition::read_table(disk);
        if (found.k != partition::kind::gpt)
          co_return !was_done;
        auto settings = co_await partition::open(disk, "settings");
        co_return co_await has_text(settings, 0, "ready for settings");
      },
      {.tries = 6});
  CHECK(tried.ok());
  // Also when the first sector goes bad after the cut, and a call believes the second copy.
  const auto believed = [](simulated_disk& disk, random::entropy_ref numbers) -> task<bool> {
    disk.fail_reads(0, 2);
    bool is_made = true;
    try {
      co_await prepared(disk, numbers);
    } catch (const io_failure&) {
      is_made = false; // the disk is not taken for this program's
    }
    disk.fail_reads(0, 0);
    if (!is_made)
      co_return true;
    auto settings = co_await partition::open(disk, "settings");
    co_return co_await has_text(settings, 0, "ready for settings");
  };
  const auto worn = block::at_every_cut(
      new_disks()[1], [&](auto& disk) { return prepared(disk, chance); },
      [&](simulated_disk& disk) { return believed(disk, chance); }, {.tries = 24});
  CHECK(worn.ok());
}

namespace {
task<void> fails_at(simulated_disk&, std::string_view name, unsigned& calls) {
  ++calls;
  if (name == "log")
    raise<invalid_argument>(errc::out_of_range);
  co_return;
}
} // namespace

TEST_CASE("make_table: the program is called once for each new partition, and what it throws goes "
          "to the caller") {
  random::seeded_source chance(9);
  simulated_disk disk(blank());
  unsigned calls = 0;
  const auto broken =
      run(disk, partition::make_table(disk, door, chance, [&](auto& part, std::string_view name) {
            return fails_at(part.inner(), name, calls);
          }));
  CHECK(broken.kind == thrown::invalid_argument && broken.code == errc::out_of_range);
  CHECK_EQ(calls, 2u);
  const auto none = run(disk, partition::open(disk, "settings"));
  CHECK(none.threw(disk_error::no_table));
  // The next call does all of it, and one more nothing.
  for (int times = 0; times < 2; ++times)
    REQUIRE(run(disk, partition::make_table(disk, door, chance, preparer)).good());
  for (const partition::new_partition& one : door) {
    auto part = run(disk, partition::open(disk, one.name));
    REQUIRE(part.good());
    bool right = false;
    const auto look_at = [](auto& in, std::string_view name, bool& out) -> task<void> {
      out = co_await has_text(in, 0, std::string(ready) + std::string(name));
    };
    REQUIRE(run(disk, look_at(*part.value, one.name, right)).good());
    CHECK(right);
  }
  const std::uint64_t writes = disk.stats().writes;
  REQUIRE(run(disk, partition::make_table(disk, door, chance, preparer)).good());
  CHECK_EQ(disk.stats().writes, writes);
  // A person's word: all of it again.
  REQUIRE(run(disk, partition::erase_whole_disk(disk, only_settings, chance, preparer)).good());
  CHECK(is_right(disk));
}
