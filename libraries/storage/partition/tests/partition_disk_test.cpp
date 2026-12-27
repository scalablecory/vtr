// disk.hpp: a table made on a new disk and on no other, also when the power goes at any write of
// it, and partitions opened by their names.
#include "disk_kit.hpp"

#include <vtr/block/at_every_cut.hpp>
#include <vtr/testing/testing.hpp>

#include <string>

using namespace disk_tests;
using partition::disk_error;
using partition::kind;

namespace {

// make_table() refuses `on` for that reason and writes nothing.
bool refuses(const image& on, disk_error why,
             std::span<const partition::new_partition> parts = door,
             const block::memory_options& how = {}) {
  simulated_disk disk(on, how);
  const auto ended = make(disk, parts);
  return ended.threw(why) && disk.stats().writes == 0 && bytes_of(disk) == on;
}

} // namespace

TEST_CASE("make_table: a new disk has the partitions that were asked for, at whole MiB") {
  for (const std::uint32_t size : {512u, 4096u}) {
    simulated_disk disk(blank(), {.block_size = size});
    REQUIRE(make(disk).good());
    CHECK(is_whole(disk));
    const auto found = run(disk, partition::read_table(disk));
    REQUIRE(found.good());
    const auto parts = found.value->partitions();
    REQUIRE(parts.size() == 2);
    CHECK_EQ(std::string(parts[0].name_text()), std::string("settings"));
    CHECK_EQ(std::string(parts[1].name_text()), std::string("log"));
    CHECK_EQ(parts[0].first * size, mib);
    CHECK_EQ(parts[0].count * size, mib);
    CHECK_EQ(parts[1].first * size, 2 * mib);
    CHECK_EQ(parts[1].count * size, 5 * mib); // the last MiB has the second copy
    CHECK(parts[0].type == partition::type_guid::program_data);
    CHECK_EQ(std::string(parts[0].type_name()), std::string("a program's data"));
    // Four numbers that were drawn, each of them another.
    CHECK(parts[0].unique != parts[1].unique);
    CHECK(parts[0].unique != found.value->disk_guid && !found.value->disk_guid.is_zero());
    CHECK_EQ(parts[0].unique.bytes[7] >> 4, 4);
    CHECK_EQ(parts[0].unique.bytes[8] >> 6, 2);
    // Block 0 is what other tools expect: no program, one entry, the 55AAh.
    const image all = bytes_of(disk);
    CHECK(std::ranges::all_of(std::span(all).first(446),
                              [](std::byte b) { return b == std::byte{}; }));
    CHECK(all[450] == std::byte{0xee} && all[510] == std::byte{0x55} &&
          all[511] == std::byte{0xaa});
    disk.power_cut(block::lose_every_unflushed_write);
    disk.power_on();
    CHECK(bytes_of(disk) == all);
  }
}

TEST_CASE(
    "make_table: a disk that has just this table is not written to, whoever's numbers it has") {
  simulated_disk disk(made());
  CHECK(make(disk, door, 99).good());
  CHECK_EQ(disk.stats().writes, 0u);
  simulated_disk locked(made(), {.read_only = true});
  CHECK(make(locked).good());
}

TEST_CASE("make_table: a disk with another table is refused, and the text says how it differs") {
  constexpr partition::new_partition larger[] = {{.name = "settings", .bytes = 2 * mib},
                                                 {.name = "log"}};
  constexpr partition::new_partition turned[] = {{.name = "log", .bytes = mib},
                                                 {.name = "settings"}};
  constexpr partition::new_partition more[] = {
      {.name = "settings", .bytes = mib}, {.name = "log", .bytes = mib}, {.name = "third"}};
  constexpr partition::new_partition typed[] = {
      {.name = "settings", .bytes = mib},
      {.name = "log", .type = partition::type_guid::linux_data}};
  CHECK(refuses(made(), disk_error::other_sizes, larger));
  CHECK(refuses(made(), disk_error::other_table, turned));
  CHECK(refuses(made(), disk_error::other_table, more));
  CHECK(refuses(made(), disk_error::other_table, std::span(door).first(1)));
  CHECK(refuses(made(), disk_error::other_types, typed));

  image old_kind = blank();
  const partition::mbr_entry entry{.type = 0x0c, .first = 2048, .count = 1000};
  REQUIRE(partition::build_mbr(std::span(old_kind).first(512), {&entry, 1}, 7));
  CHECK(refuses(old_kind, disk_error::other_table));
  image no_partition = blank(); // as a tool makes it that was asked for a table alone
  REQUIRE(partition::build_gpt(no_partition, 512, partition::type_guid::efi_system, {}));
  CHECK(refuses(no_partition, disk_error::other_table));
}

TEST_CASE("make_table: a card that was copied to a larger one keeps its last partition's size") {
  image larger = made();
  const std::size_t small = larger.size();
  larger.resize(small + 8 * mib);
  simulated_disk disk(larger); // its second copy lies where the smaller card ended
  CHECK(make(disk).good());
  CHECK_EQ(disk.stats().writes, 0u);
  CHECK(run(disk, partition::open(disk, "log")).good());
  // Where the last one was given a size, that is what it has to be.
  constexpr partition::new_partition fixed[] = {{.name = "settings", .bytes = mib},
                                                {.name = "log", .bytes = 2 * mib}};
  CHECK(refuses(larger, disk_error::other_sizes, fixed));
}

TEST_CASE("make_table: a new partition begins with zeros, whatever the disk had there") {
  image flash = blank(8, std::byte{0xff});
  simulated_disk disk(flash);
  REQUIRE(make(disk).good());
  for (const std::uint64_t at : {mib, 2 * mib})
    CHECK(std::ranges::all_of(disk.visible().subspan(static_cast<std::size_t>(at), mib),
                              [](std::byte b) { return b == std::byte{0}; }));
}

TEST_CASE("make_table: a disk on which anything is, is refused and not written to") {
  const auto refused_with = [](std::size_t at, std::string_view text) {
    image on = blank();
    put(on, at, text);
    return refuses(on, disk_error::has_data);
  };
  CHECK(refused_with(0, "\xeb"));         // a volume or a program
  CHECK(refused_with(130, "x"));          // in block 0, where the mark would have a letter
  CHECK(refused_with(1024 + 56, "\x53")); // where ext has its number
  CHECK(refused_with(5 * mib + 77, "a photo"));
  CHECK(refused_with(8 * mib - 1, "z"));
  // A table of the old kind without an entry, but with a program, or with something behind it.
  image empty_table = blank();
  REQUIRE(partition::build_mbr(std::span(empty_table).first(512), {}, 0x12345678));
  image with_program = empty_table;
  put(with_program, 0, "\xfa");
  CHECK(refuses(with_program, disk_error::has_data));
  image with_data = empty_table;
  put(with_data, 4 * mib, "a photo");
  CHECK(refuses(with_data, disk_error::has_data));
  // With blocks of 4096 bytes there is more behind the first 512.
  image larger = blank();
  put(larger, 3000, "x");
  CHECK(refuses(larger, disk_error::has_data, door, {.block_size = 4096}));
}

TEST_CASE("make_table: a mark or a table that was begun permits it, unless another system wrote "
          "since") {
  image marked = blank();
  partition::put_format_mark(std::span(marked).first(512));
  put(marked, 5 * mib, "left of a volume whose format was begun");
  image begun = blank();
  partition::detail::put_begun_table(std::span(begun).first(512), begun.size() / 512);
  for (const image& on : {marked, begun}) {
    simulated_disk disk(on);
    CHECK(make(disk).good());
    CHECK(is_whole(disk));
    image with_ext = on;
    put(with_ext, 1024 + 56, "\x53\xef");
    CHECK(refuses(with_ext, disk_error::has_data));
  }
  // The same block 0 with one other byte in it is not ours.
  for (const std::size_t at : {0u, 119u, 200u, 446u, 460u, 480u, 511u}) {
    image other = begun;
    other[at] ^= std::byte{0x20};
    CHECK(refuses(other, disk_error::has_data));
  }
}

TEST_CASE("make_table: what is no table is refused before the disk is looked at") {
  using parts = std::vector<partition::new_partition>;
  const auto refused = [](const parts& wanted, disk_error why) {
    simulated_disk disk(blank());
    return make(disk, wanted).threw(why) && disk.stats().reads + disk.stats().writes == 0;
  };
  const std::string long_name(37, 'n');
  CHECK(refused({}, disk_error::bad_size));
  CHECK(refused(parts(33, {.name = "n", .bytes = 1}), disk_error::bad_size));
  CHECK(refused({{.name = "a"}, {.name = "b"}}, disk_error::bad_size));
  CHECK(refused({{.name = "a", .type = {}}}, disk_error::bad_size));
  CHECK(refused({{.name = ""}}, disk_error::bad_name));
  CHECK(refused({{.name = long_name}}, disk_error::bad_name));
  CHECK(refused({{.name = "a\nb"}}, disk_error::bad_name));
  CHECK(refused({{.name = "\xff"}}, disk_error::bad_name));
  CHECK(refused({{.name = "a", .bytes = 1}, {.name = "a", .bytes = 1}}, disk_error::bad_name));
  CHECK(refused({{.name = "a", .bytes = 6 * mib + 1}}, disk_error::too_small));
  CHECK(refused({{.name = "a", .bytes = 6 * mib}, {.name = "b"}}, disk_error::too_small));
  CHECK(refused({{.name = "a", .bytes = ~std::uint64_t{0}}}, disk_error::too_small));
  simulated_disk tiny({.blocks = 60});
  CHECK(make(tiny).threw(disk_error::too_small));
  simulated_disk disk(blank());
  CHECK(make(disk, parts{{.name = "a", .bytes = 6 * mib}}).good());
}

TEST_CASE("make_table: a disk that is locked, and a source without a number, are told") {
  simulated_disk locked(blank(), {.read_only = true});
  const auto on_locked = make(locked);
  CHECK(on_locked.kind == thrown::state_conflict && on_locked.code == errc::read_only);
  // A card whose switch says so, and that would take the writes.
  struct switched : simulated_disk {
    using simulated_disk::simulated_disk;
    [[nodiscard]] io::block_geometry geometry() const noexcept {
      io::block_geometry shape = simulated_disk::geometry();
      shape.read_only = true;
      return shape;
    }
  };
  switched card(blank());
  random::seeded_source source(1);
  const auto on_card = run(card, partition::make_table(card, door, source));
  CHECK(on_card.kind == thrown::state_conflict && on_card.code == errc::read_only);
  CHECK_EQ(card.stats().writes, 0u);
  struct dry {
    static bool fill(std::span<std::byte>) { return false; }
  };
  simulated_disk disk(blank());
  dry chance;
  CHECK(run(disk, partition::make_table(disk, door, chance)).kind == thrown::io_failure);
  CHECK_EQ(disk.stats().writes, 0u);
}

namespace {

task<void> make_on(simulated_disk& disk, random::entropy_ref chance) {
  return partition::make_table(disk, only_settings, chance);
}
// After a cut the disk has the table, whole, or none that a program could take for one. The same
// call then finishes, and the partition opens.
task<bool> finishes(simulated_disk& disk, bool was_done, random::entropy_ref chance) {
  const auto before = co_await partition::read_table(disk);
  if (was_done && before.k != kind::gpt)
    co_return false;
  if (before.k != kind::none && (before.k != kind::gpt || before.copies_differ ||
                                 before.primary != partition::copy_state::sound ||
                                 before.backup != partition::copy_state::sound))
    co_return false;
  co_await make_on(disk, chance);
  const auto settings = co_await partition::open(disk, "settings");
  const io::block_geometry shape = settings.geometry();
  const std::uint64_t bytes = shape.block_count * shape.block_size;
  co_return bytes == settings_bytes;
}

// How often each cut is tried with other bytes. Under a sanitizer all of the cuts are there and
// fewer draws of each, or the test takes over a minute.
#if defined(__SANITIZE_ADDRESS__)
constexpr std::uint32_t draws = 2, outer_draws = 1;
#elif defined(__has_feature)
constexpr std::uint32_t draws = __has_feature(address_sanitizer) ? 2 : 12;
constexpr std::uint32_t outer_draws = __has_feature(address_sanitizer) ? 1 : 3;
#else
constexpr std::uint32_t draws = 12, outer_draws = 3;
#endif

} // namespace

TEST_CASE("make_table: after a power cut at any write the same call finishes") {
  random::seeded_source source(3);
  const random::entropy_ref chance(source);
  for (const image& on : new_disks())
    for (const std::uint32_t size : {512u, 4096u}) {
      const auto tried = block::at_every_cut(
          on, [&](auto& disk) { return make_on(disk, chance); },
          [&](auto& disk, bool was_done) { return finishes(disk, was_done, chance); },
          {.tries = draws, .disk = {.block_size = size}});
      CHECK(tried.ok());
      CHECK_EQ(tried.wrong, 0u);
      CHECK(tried.writes >= 9);
    }
}

namespace {
// What a cut left on `disk` is what a second one meets, at each write of the next call.
task<bool> cut_again(simulated_disk& disk, random::entropy_ref chance, std::uint64_t& cuts) {
  const auto again = block::at_every_cut(
      disk.visible(), [&](auto& next) { return make_on(next, chance); },
      [&](auto& next, bool was_done) { return finishes(next, was_done, chance); },
      {.tries = 2, .disk = {.block_size = 4096}});
  cuts += again.cuts;
  co_return again.wrong == 0;
}
} // namespace

TEST_CASE("make_table: after two power cuts, one at any write and one at any write of the next "
          "call, the third call finishes") {
  random::seeded_source source(4);
  const random::entropy_ref chance(source);
  std::uint64_t second_cuts = 0;
  for (const image& on : new_disks()) {
    const auto outer = block::at_every_cut(
        on, [&](auto& disk) { return make_on(disk, chance); },
        [&](auto& disk) { return cut_again(disk, chance, second_cuts); },
        {.tries = outer_draws, .disk = {.block_size = 4096}});
    CHECK(outer.ok());
  }
  CHECK(second_cuts > 300 * outer_draws);
}

TEST_CASE("make_table: each step of block 0 is recognized when any bytes of it have arrived") {
  // Wholly by hand, since a cut draws its bytes: every place at which one step ends and the last
  // one goes on, from either side.
  std::vector<image> steps = {image(small_disk)};
  const auto add = [&](auto change) {
    image next = steps.back();
    change(std::span(next).first(512));
    steps.push_back(std::move(next));
  };
  const std::uint64_t blocks = small_disk / 512;
  add([](auto first) { partition::put_format_mark(first); });
  // The copies come with the mark in block 0.
  {
    simulated_disk disk(image(small_disk, std::byte{0}));
    (void)make(disk, only_settings);
    image with_copies = bytes_of(disk);
    std::ranges::copy(std::span(steps.back()).first(512), with_copies.begin());
    steps.push_back(with_copies);
  }
  add([&](auto first) { partition::detail::put_begun_table(first, blocks); });
  add([](auto first) {
    first[510] = std::byte{0x55};
    first[511] = std::byte{0xaa};
  });
  add([](auto first) { (void)partition::detail::take_mark_away(first); });
  {
    // They are what make_table() writes to block 0, one after the other.
    simulated_disk disk(image(small_disk, std::byte{0}));
    random::seeded_source chance(1);
    ending<> out;
    start_detached(watched(partition::make_table(disk, only_settings, chance), out));
    std::vector<image> seen = {image(512)};
    while (disk.poll())
      if (const auto now = disk.visible().first(512); !std::ranges::equal(now, seen.back()))
        seen.emplace_back(now.begin(), now.end());
    steps.erase(steps.begin() + 2); // the one with the copies has the same block 0
    REQUIRE(seen.size() == steps.size());
    for (std::size_t step = 0; step < seen.size(); ++step)
      CHECK(std::ranges::equal(seen[step], std::span(steps[step]).first(512)));
  }
  for (std::size_t step = 1; step < steps.size(); ++step)
    for (std::size_t at = 0; at <= 512; at += at >= 440 ? 1 : 40)
      for (const bool new_first : {true, false}) {
        image torn = steps[step];
        const image& other = steps[step - 1];
        if (new_first)
          std::copy(other.begin() + static_cast<std::ptrdiff_t>(at), other.begin() + 512,
                    torn.begin() + static_cast<std::ptrdiff_t>(at));
        else
          std::copy(other.begin(), other.begin() + static_cast<std::ptrdiff_t>(at), torn.begin());
        simulated_disk disk(torn);
        REQUIRE(make(disk, only_settings).good());
        CHECK(run(disk, partition::open(disk, "settings")).good());
        CHECK(std::ranges::all_of(disk.visible().first(446),
                                  [](std::byte b) { return b == std::byte{}; }));
      }
}

TEST_CASE("make_table: a request that fails is thrown, at each of them, and the next call "
          "finishes") {
  for (const std::uint32_t size : {512u, 4096u})
    for (std::uint32_t good = 0;; ++good) {
      simulated_disk disk(blank(4), {.block_size = size});
      random::seeded_source chance(1);
      ending<> out;
      start_detached(watched(partition::make_table(disk, door, chance), out));
      for (std::uint32_t done = 0; done < good && disk.poll(); ++done) {
      }
      if (out.good()) {
        CHECK(good > 20);
        break;
      }
      disk.power_cut({.seed = good});
      while (disk.poll()) {
      }
      disk.power_on();
      CHECK(out.kind == thrown::io_failure);
      REQUIRE(make(disk).good());
      CHECK(is_whole(disk));
    }
}

TEST_CASE("make_table: a task that is destroyed on its way leaves the disk none of its memory") {
  for (std::uint32_t good = 0; good < 120; good += 3) {
    simulated_disk disk(blank(4), {.block_size = 4096});
    random::seeded_source chance(1);
    {
      auto work = partition::make_table(disk, door, chance);
      work.handle().resume();
      for (std::uint32_t done = 0; done < good && !work.done() && disk.poll(); ++done) {
      }
    }
    while (disk.poll()) {
    }
    REQUIRE(make(disk).good());
    CHECK(is_whole(disk));
  }
}

namespace {
// The old table with one partition, the new one, or none.
task<bool> can_erase_again(simulated_disk& disk, bool was_done, random::entropy_ref chance) {
  partition::table<partition::most_partitions> found;
  bool is_damaged = false; // the old one: its block was written in part
  try {
    found = co_await partition::read_table(disk);
  } catch (const malformed_data&) {
    is_damaged = true;
  }
  const bool is_old = is_damaged || (found.k == kind::mbr && found.count == 1);
  const bool is_new = found.k == kind::gpt && found.find("settings");
  if (was_done ? !is_new : !is_old && !is_new && found.k != kind::none)
    co_return false;
  co_await partition::erase_whole_disk(disk, door, chance);
  const auto settings = co_await partition::open(disk, "settings");
  co_return settings.geometry().block_count == 2048;
}
} // namespace

TEST_CASE("erase_whole_disk: any disk gets the table, and nothing of an old volume begins in a new "
          "partition") {
  random::seeded_source chance(5);
  image used = blank();
  std::ranges::fill(used, std::byte{0x5a});
  const partition::mbr_entry entry{.type = 0x0c, .first = 2048, .count = 4000};
  REQUIRE(partition::build_mbr(std::span(used).first(512), {&entry, 1}, 7));
  simulated_disk disk(used);
  REQUIRE(run(disk, partition::erase_whole_disk(disk, door, chance)).good());
  CHECK(is_whole(disk));
  const image all = bytes_of(disk);
  const auto empty = [&](std::uint64_t from, std::uint64_t count) {
    return std::ranges::all_of(
        std::span(all).subspan(static_cast<std::size_t>(from), static_cast<std::size_t>(count)),
        [](std::byte b) { return b == std::byte{}; });
  };
  CHECK(empty(mib, 2 * mib));
  CHECK(!empty(3 * mib, 512));

  // Cut at each write: the old table, or none, or the new one; and it can be done again.
  const auto tried = block::at_every_cut(
      used, [&](auto& on) { return partition::erase_whole_disk(on, door, chance); },
      [&](auto& on, bool was_done) {
        return can_erase_again(on, was_done, random::entropy_ref(chance));
      },
      {.tries = 4});
  CHECK(tried.ok());
}

TEST_CASE("open: a partition is found by its name, or it is said why not") {
  simulated_disk disk(made());
  const auto opened = run(disk, partition::open(disk, "log"));
  REQUIRE(opened.good());
  CHECK_EQ(opened.value->geometry().block_count, 5u * 2048);
  CHECK(run(disk, partition::open(disk, "Log")).threw(disk_error::no_partition));
  CHECK(run(disk, partition::open(disk, "lo")).threw(disk_error::no_partition));
  CHECK(run(disk, partition::open(disk, "")).threw(disk_error::no_partition));

  simulated_disk none(blank());
  CHECK(run(none, partition::open(none, "log")).threw(disk_error::no_table));

  image old_kind = blank();
  const partition::mbr_entry entry{.type = 0x0c, .first = 2048, .count = 1000};
  REQUIRE(partition::build_mbr(std::span(old_kind).first(512), {&entry, 1}, 7));
  simulated_disk old_disk(old_kind);
  CHECK(run(old_disk, partition::open(old_disk, "log")).threw(disk_error::no_names));

  const auto of = [](std::size_t count, const char* last) {
    std::vector<partition::gpt_spec> parts;
    for (std::size_t at = 0; at < count; ++at)
      parts.push_back({.type = partition::type_guid::linux_data,
                       .first = 2048 + at,
                       .last = 2048 + at,
                       .name = at + 1 == count ? last
                               : at == 0       ? "log"
                                               : "other"});
    image out = blank();
    REQUIRE(partition::build_gpt(out, 512, partition::type_guid::basic_data, parts));
    return out;
  };
  simulated_disk twice(of(3, "log"));
  CHECK(run(twice, partition::open(twice, "log")).threw(disk_error::same_names));
  simulated_disk full(of(32, "last"));
  CHECK(run(full, partition::open(full, "last")).good());
  simulated_disk many(of(33, "last"));
  CHECK(run(many, partition::open(many, "log")).threw(disk_error::too_many));
}

TEST_CASE("open: a damaged first copy is said with what helps, and a damaged second one is not in "
          "the way") {
  image first_gone = made();
  first_gone[512 + 60] ^= std::byte{1};
  simulated_disk disk(first_gone);
  const auto opened = run(disk, partition::open(disk, "settings"));
  CHECK(opened.threw(disk_error::first_copy_damaged) && opened.kind == thrown::malformed_data);
  // The way to the settings that is left when repair() refuses too.
  const auto found = run(disk, partition::read_table(disk));
  REQUIRE(found.good());
  CHECK(found.value->primary == partition::copy_state::damaged);
  const auto part = found.value->find("settings");
  REQUIRE(part.has_value());
  CHECK_EQ(part->on(disk).geometry().block_count, 2048u);

  image second_gone = made();
  second_gone[second_gone.size() - 512] ^= std::byte{1};
  simulated_disk other(second_gone);
  CHECK(run(other, partition::open(other, "settings")).good());

  first_gone[first_gone.size() - 512] ^= std::byte{1};
  simulated_disk neither(first_gone);
  const auto lost = run(neither, partition::open(neither, "settings"));
  CHECK(lost.kind == thrown::malformed_data && lost.table == partition::error::bad_crc);

  simulated_disk unread(made());
  unread.fail_reads(1, 1);
  CHECK(run(unread, partition::open(unread, "settings")).threw(disk_error::first_copy_unreadable));
  simulated_disk dead(made());
  dead.fail_reads(0, 1);
  const auto from_dead = run(dead, partition::open(dead, "settings"));
  CHECK(from_dead.kind == thrown::io_failure && !from_dead.why);
}

namespace {
// A card that has no medium until somebody looks for one.
struct sleeping_card : simulated_disk {
  using simulated_disk::simulated_disk;
  bool awake = false, is_there = true;
  int looked = 0;
  [[nodiscard]] io::block_geometry geometry() const noexcept {
    io::block_geometry shape = simulated_disk::geometry();
    if (!awake)
      shape.block_count = 0;
    return shape;
  }
  task<io::result<void>> find_medium(io::cancel_token) {
    ++looked;
    if (!is_there)
      co_return std::unexpected(io::error::not_connected);
    awake = true;
    co_return io::result<void>{};
  }
};
} // namespace

TEST_CASE("open and make_table: a card that was not looked for yet is, once") {
  sleeping_card card(blank());
  random::seeded_source chance(1);
  CHECK(run(card, partition::make_table(card, door, chance)).good());
  CHECK(run(card, partition::open(card, "settings")).good());
  CHECK_EQ(card.looked, 1);
  sleeping_card none(blank());
  none.is_there = false;
  const auto opened = run(none, partition::open(none, "settings"));
  CHECK(opened.kind == thrown::io_failure && opened.code == errc::not_connected);
}

namespace {
// A card whose size is known and that did not start: it answers `why` until it is looked for.
struct half_started_card : simulated_disk {
  using simulated_disk::simulated_disk;
  errc why = errc::closed;
  bool awake = false;
  int looked = 0;
  auto read_blocks(std::uint64_t first, std::uint32_t count, lease buffer,
                   io::cancel_token stop = {}) {
    if (!awake)
      raise<io_failure>(why);
    return simulated_disk::read_blocks(first, count, std::move(buffer), stop);
  }
  task<io::result<void>> find_medium(io::cancel_token) {
    ++looked;
    awake = true;
    co_return io::result<void>{};
  }
};
} // namespace

TEST_CASE("open: a card that knows its size and did not start is looked for again") {
  half_started_card card(made());
  CHECK(run(card, partition::open(card, "settings")).good());
  CHECK_EQ(card.looked, 1);
  half_started_card broken(made());
  broken.why = errc::io_failure; // a bad block is no reason to start a card anew
  CHECK(run(broken, partition::open(broken, "settings")).kind == thrown::io_failure);
  CHECK_EQ(broken.looked, 0);
}

TEST_CASE("identify: what a disk without a table holds, in one line, and a failed read is thrown") {
  image volume = blank(1);
  put(volume, 0,
      "\xeb\x76\x90"
      "EXFAT   ");
  volume[510] = std::byte{0x55};
  volume[511] = std::byte{0xaa};
  for (const auto& [on, wanted] : {std::pair{blank(1), partition::contents::nothing_known},
                                   std::pair{volume, partition::contents::exfat}}) {
    simulated_disk disk(on);
    const auto what = run(disk, partition::identify(disk));
    REQUIRE(what.good());
    CHECK(*what.value == wanted);
    CHECK_EQ(disk.stats().writes, 0u);
  }
  simulated_disk broken(blank(1));
  broken.fail_reads(0, 1);
  CHECK(run(broken, partition::identify(broken)).kind == thrown::io_failure);
}

TEST_CASE("a partition's name and type as text, whatever a stranger wrote there") {
  partition::partition_info part;
  const auto text = [&](std::u16string_view name) {
    part.name = {};
    std::ranges::copy(name, part.name.begin());
    return std::string(part.name_text());
  };
  CHECK_EQ(text(u"log"), std::string("log"));
  CHECK_EQ(text(u""), std::string(""));
  CHECK_EQ(text(u"\u00e9\u20ac\U0001f600"), std::string("\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80"));
  const char16_t half[] = {'a', 0xd83d, 'b', 0xde00, 0x1b, 'c'};
  CHECK_EQ(text({half, 6}), std::string("a\xef\xbf\xbd"
                                        "b\xef\xbf\xbd\xef\xbf\xbd"
                                        "c"));
  CHECK_EQ(text(std::u16string(36, u'\u20ac')).size(), 108u);

  part.type = partition::type_guid::efi_system;
  CHECK_EQ(std::string(part.type_name()), std::string("EFI system"));
  part.type.bytes[3] ^= 1;
  CHECK_EQ(std::string(part.type_name()), std::string("unknown"));
  part.type = {};
  part.mbr_type = 0x07;
  CHECK_EQ(std::string(part.type_name()), std::string("NTFS or exFAT"));
}

TEST_CASE("table::find: names in UTF-8, compared up to their ends") {
  partition::table<4> there;
  there.k = kind::gpt;
  there.count = 2;
  std::ranges::copy(std::u16string_view(u"caf\u00e9\U0001f600"), there.parts[0].name.begin());
  std::ranges::copy(std::u16string_view(u"log\0x", 5), there.parts[1].name.begin());
  there.parts[1].first = 7;
  CHECK(there.find("caf\xc3\xa9\xf0\x9f\x98\x80").has_value());
  CHECK(!there.find("cafe").has_value());
  REQUIRE(there.find("log").has_value());
  CHECK_EQ(there.find("log")->first, 7u);
  for (const char* no_utf8 : {"\xc0\x80", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xc3", "\x80"})
    CHECK(!there.find(no_utf8).has_value());
}
