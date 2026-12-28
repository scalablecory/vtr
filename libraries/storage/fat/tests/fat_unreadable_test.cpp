// A camera is switched off while it saves, and its card cannot read the sector that was being
// written then, as on a drive that checks each sector. sim::search looks for an evening after
// which the card does not open, has lost a photo that was called saved, or cannot take the next
// one. What must be there comes from what the camera was told: a photo counts when sync() has
// returned. Mirrored in libraries/storage/exfat/tests/exfat_unreadable_test.cpp: change both.
#include "harness.hpp"
#include "host_tools.hpp"

#include <vtr/sim/search.hpp>

#include <string>
#include <vector>

namespace {
using namespace vtr;
using namespace vtr::fat::testing;
using block::block_health;
using fat::fat_type;

using repaired = fat::result<fat::check_report>;
template <class F>
repaired repair(F& f) {
  std::vector<std::uint64_t> bits(fat::repair_bitmap_words(f.vol.geometry()));
  return wait(f.drive.dev, fat::repair(f.vol, std::span(bits)));
}
// With the word that sector 0 may be written from its copy.
template <class F>
repaired repair_from_copies(F& f) {
  std::vector<std::uint64_t> bits(fat::repair_bitmap_words(f.vol.geometry()));
  return wait(f.drive.dev, fat::repair(f.vol, std::span(bits), {.from_copies = true}));
}

struct photo {
  std::string name;
  std::vector<std::byte> bytes;
};
photo photo_number(unsigned n) {
  return {"/photos/evening " + std::to_string(n) + ".jpg", pattern(n, 900 + 300 * n)};
}

// A card with two photos, unmounted.
std::vector<std::byte> card_with_photos(std::size_t blocks) {
  disk d(blocks, false);
  REQUIRE(format(d, blocks == fat32_blocks ? fat32_options()
                                           : fat::format_options{.sectors_per_cluster = 1}));
  fs<> f(d);
  REQUIRE(f.mount());
  REQUIRE(f.mkdir("/photos"));
  for (const unsigned n : {1u, 2u}) {
    const photo one = photo_number(n);
    REQUIRE(f.put(one.name, one.bytes));
  }
  REQUIRE(f.unmount());
  return d.media;
}

// What a sector is for, in the words of the story.
const char* use_of(const fat::layout& on, std::uint64_t lba) {
  return lba == 0                                           ? "the first sector"
         : on.fsinfo_sector != 0 && lba == on.fsinfo_sector ? "the note of free space"
         : lba < on.reserved                                ? "a reserved sector"
         : lba < on.reserved + on.fat_sectors               ? "the first table"
         : lba < on.root_start                              ? "the second table"
                                                            : "a directory or a file";
}

// `card`: with two photos. The seed says during which write the camera is switched off.
void switched_off_while_saving(sim::trial& t, const std::vector<std::byte>& card) {
  disk d(card);
  std::vector<block_health> health(card.size() / 512, block_health::sound);
  d.dev.torn_blocks_fail(health);
  const auto layout = fat::parse_boot_sector(card, 512, card.size() / 512).value();
  std::vector<photo> saved{photo_number(1), photo_number(2)};

  const std::uint64_t at = 1 + t.dice().below(24);
  d.dev.cut_power_after_writes(at, {.seed = t.dice().next()});
  {
    fs<> camera(d);
    if (camera.mount())
      for (unsigned n = 3; n < 5; ++n) {
        const photo one = photo_number(n);
        if (!camera.put(one.name, one.bytes) || !camera.sync())
          break;
        saved.push_back(one);
        t.note("photo {} is saved", n);
      }
    if (d.dev.powered())
      (void)camera.unmount();
  }
  if (d.dev.powered())
    d.dev.power_cut({.seed = t.dice().next()});
  t.note("the camera is switched off, at write {}", at);
  d.dev.power_on();
  bool files_can_be_read = true;
  for (std::uint64_t lba = 0; lba < health.size(); ++lba)
    if (health[lba] == block_health::unreadable) {
      t.note("sector {} cannot be read any more: {}", lba, use_of(layout, lba));
      files_can_be_read = files_can_be_read && lba < layout.root_start;
    }

  fs<> camera(d);
  const auto opened = camera.mount();
  t.must(opened.has_value(), "the card opens again: {}",
         opened ? "yes" : fat::describe(opened.error()));
  if (!files_can_be_read)
    return; // README, "Known hazards": what stood in such a sector is gone
  for (const photo& one : saved) {
    auto got = camera.get(one.name);
    if (!got) { // only the second table says where it is: a check shows that this is right
      t.must(got.error() == fat::error::reads_copy, "{} is not given: {}", one.name,
             fat::describe(got.error()));
      t.must(camera.check().unreadable, "the check says that a sector is lost");
      got = camera.get(one.name);
    }
    t.must(same(got, one.bytes), "{} was saved and is there", one.name);
  }
  if (camera.vol.needs_repair()) {
    const auto mended = repair(camera);
    t.must(mended.has_value(), "the card is repaired: {}",
           mended ? "yes" : fat::describe(mended.error()));
  }
  const photo next = photo_number(9);
  t.must(camera.put(next.name, next.bytes) && camera.unmount(), "the next photo is saved");
  saved.push_back(next);
  t.must(std::ranges::count(std::span(health).first(layout.root_start), block_health::unreadable) ==
             0,
         "each table and what stands before them can be read again");
  // Another system reads the first table and may write over the second one.
  const auto table = [&](std::uint64_t number) {
    return std::span(d.media).subspan((layout.reserved + number * layout.fat_sectors) * 512,
                                      std::size_t{layout.fat_sectors} * 512);
  };
  t.must(std::ranges::equal(table(0), table(1)), "both tables say the same");
  fs<> again(d);
  t.must(again.mount({.read_only = true}).has_value() && !again.vol.was_dirty(),
         "the card was put away properly");
  t.must(again.check().clean(), "nothing is wrong with the card");
  for (const photo& one : saved)
    t.must(same(again.get(one.name), one.bytes), "{} is there in the end", one.name);
}

// Night after night the camera is switched off as it starts, while it repairs the card too.
void switched_off_during_the_repair(sim::trial& t, const std::vector<std::byte>& card) {
  const auto layout = fat::parse_boot_sector(card, 512, card.size() / 512).value();
  disk d(card);
  std::vector<block_health> health(card.size() / 512, block_health::sound);
  d.dev.torn_blocks_fail(health);
  // The first evening tore the sector of the table that has the card's mark.
  health[layout.reserved] = block_health::unreadable;
  for (int night = 1; night <= 4; ++night) {
    const std::uint64_t at = 1 + t.dice().below(8);
    d.dev.cut_power_after_writes(at, {.seed = t.dice().next()});
    {
      fs<> camera(d);
      if (camera.mount() && camera.vol.needs_repair())
        (void)repair(camera);
    }
    if (d.dev.powered())
      d.dev.power_cut({.seed = t.dice().next()});
    t.note("night {}: the camera is switched off as it starts, at write {}", night, at);
    d.dev.power_on();
  }
  fs<> camera(d);
  const auto opened = camera.mount();
  t.must(opened.has_value(), "the card opens again: {}",
         opened ? "yes" : fat::describe(opened.error()));
  t.must(camera.vol.needs_repair(), "the card asks for a repair");
  t.must(repair(camera).has_value(), "the card is repaired");
  for (const unsigned n : {1u, 2u, 9u}) {
    const photo one = photo_number(n);
    t.must(n != 9 || camera.put(one.name, one.bytes), "the next photo is taken");
    t.must(same(camera.get(one.name), one.bytes), "{} is there", one.name);
  }
  t.must(camera.unmount().has_value(), "the card is put away");
  t.must(std::ranges::count(health, block_health::unreadable) == 0, "every sector can be read");
  fs<> again(d);
  t.must(again.mount({.read_only = true}) && !again.vol.was_dirty() && again.check().clean(),
         "nothing is wrong with the card");
}

void expect_photos(fs<>& f) {
  for (const unsigned n : {1u, 2u})
    CHECK(same(f.get(photo_number(n).name), photo_number(n).bytes));
}

// What Linux's own checker says of the card, where it is installed.
void expect_linux_finds_nothing(const disk& d) {
  const std::string fsck = tool("fsck.fat");
  if (fsck.empty())
    return;
  temp_file image;
  image.store(d.media);
  CHECK_EQ(sh(fsck + " -n " + image.path), 0);
}

} // namespace

TEST_CASE("fat unreadable: a camera that is switched off again while it repairs its card") {
  CHECK(sim::search(300, switched_off_during_the_repair, card_with_photos(4400)));
  CHECK(sim::search(40, switched_off_during_the_repair, card_with_photos(fat32_blocks)));
}

TEST_CASE(
    "fat unreadable: FAT32 opens from its second boot sector, which only a word writes back") {
  const auto card = card_with_photos(fat32_blocks);
  disk d(card);
  std::vector<block_health> health(fat32_blocks, block_health::sound);
  d.dev.torn_blocks_fail(health);
  health[0] = block_health::unreadable;
  std::fill_n(d.cache.begin(), 512, std::byte{0});
  std::fill_n(d.media.begin(), 512, std::byte{0});
  fs f(d);
  REQUIRE(f.mount());
  CHECK(f.vol.geometry().from_backup);
  CHECK(f.vol.needs_repair());
  expect_photos(f);
  const auto found = f.check();
  CHECK(found.unreadable);
  CHECK(!found.clean());
  CHECK(f.vol.reads_copy());
  CHECK(f.put("/too early", photo_number(9).bytes).error() == fat::error::reads_copy);
  const auto before = d.media;
  const auto unasked = repair(f);
  REQUIRE(!unasked);
  CHECK(unasked.error() == fat::error::reads_copy);
  expect_photos(f);
  CHECK(d.media == before); // nothing was written, there or anywhere
  CHECK(health[0] == block_health::unreadable);
  const auto mended = repair_from_copies(f);
  REQUIRE(mended);
  CHECK(mended->unreadable);
  CHECK(!f.vol.geometry().from_backup);
  CHECK(std::equal(d.media.begin(), d.media.begin() + 512, card.begin()));
  REQUIRE(f.put("/next", photo_number(9).bytes));
  REQUIRE(f.unmount());
  expect_linux_finds_nothing(d);
  fs again(d);
  REQUIRE(again.mount());
  CHECK(!again.vol.was_dirty());
  CHECK(!again.vol.geometry().from_backup);
  CHECK(again.check().clean());
  expect_photos(again);
}

TEST_CASE("fat unreadable: a first sector that stays bad leaves the card to be read only") {
  disk d(card_with_photos(fat32_blocks));
  d.dev.fail_reads(0, 1);
  {
    fs f(d);
    REQUIRE(f.mount());
    const auto mended = repair_from_copies(f);
    REQUIRE(!mended);
    CHECK(mended.error() == fat::error::io);
    CHECK(f.put("/next", photo_number(9).bytes).error() == fat::error::reads_copy);
    expect_photos(f);
    REQUIRE(f.unmount());
  }
  fs f(d);
  REQUIRE(f.mount());
  CHECK(f.vol.was_dirty()); // the mark stays for the next one
}

TEST_CASE("fat unreadable: the second boot sector counts only when the first cannot be read") {
  const auto card = card_with_photos(fat32_blocks);
  { // Another system took the disk: its first sector can be read.
    disk d(card);
    std::fill_n(d.media.begin(), 512, std::byte{0});
    std::fill_n(d.cache.begin(), 512, std::byte{0});
    fs f(d);
    CHECK(f.mount().error() == fat::error::not_fat);
  }
  { // The second one is no boot sector either: what is wrong is the disk.
    disk d(card);
    std::fill_n(d.media.begin() + 6 * 512, 512, std::byte{0});
    std::fill_n(d.cache.begin() + 6 * 512, 512, std::byte{0});
    d.dev.fail_reads(0, 1);
    fs f(d);
    CHECK(f.mount().error() == fat::error::io);
  }
  { // It is one, of a volume that keeps its second one elsewhere: a file's bytes, or an old disk.
    disk d(card);
    d.media[6 * 512 + 50] = d.cache[6 * 512 + 50] = std::byte{7};
    d.dev.fail_reads(0, 1);
    fs f(d);
    CHECK(f.mount().error() == fat::error::io);
  }
  { // FAT16 has none; what stands in its sixth sector is a table.
    disk d(card_with_photos(4400));
    d.dev.fail_reads(0, 1);
    fs f(d);
    CHECK(f.mount().error() == fat::error::io);
  }
}

TEST_CASE("fat unreadable: the note of free space is only a hint, and is written anew") {
  disk d(card_with_photos(fat32_blocks));
  std::vector<block_health> health(fat32_blocks, block_health::sound);
  d.dev.torn_blocks_fail(health);
  health[1] = block_health::unreadable;
  std::fill_n(d.cache.begin() + 512, 512, std::byte{0});
  std::fill_n(d.media.begin() + 512, 512, std::byte{0});
  {
    fs f(d);
    REQUIRE(f.mount());
    CHECK(f.vol.needs_repair()); // after a read that failed nothing is written unasked
    expect_photos(f);
    REQUIRE(repair(f));
    REQUIRE(f.put("/next", photo_number(9).bytes));
    REQUIRE(f.unmount());
  }
  CHECK(health[1] == block_health::sound);
  expect_linux_finds_nothing(d);
  fs f(d);
  REQUIRE(f.mount());
  CHECK(!f.check().fsinfo_stale);
}

TEST_CASE("fat unreadable: a sector of the table that goes bad while the camera is on") {
  // The photo's part of the table is not the one that the mount reads.
  disk d(fat32_blocks);
  REQUIRE(format(d, fat32_options()));
  const photo late = photo_number(5);
  std::uint64_t bad = 0;
  {
    fs f(d);
    REQUIRE(f.mount());
    REQUIRE(f.mkdir("/photos"));
    REQUIRE(f.put("/near.bin", pattern(2, 5000)));
    REQUIRE(f.put("/first.bin", pattern(1, 200 * 512)));
    REQUIRE(f.put(late.name, late.bytes));
    bad = f.vol.geometry().reserved + f.stat(late.name)->first_cluster / 128;
    REQUIRE(bad > f.vol.geometry().reserved);
    REQUIRE(f.unmount());
  }
  fs f(d);
  REQUIRE(f.mount());
  CHECK(!f.vol.needs_repair());
  d.dev.fail_reads(bad, 1);
  CHECK(f.get(late.name).error() == fat::error::io); // while it takes writes, no copy
  const auto failed = repair(f);
  REQUIRE(!failed);
  CHECK(failed.error() == fat::error::io); // written from the second table, and still bad
  CHECK(f.put("/next", photo_number(9).bytes).error() == fat::error::needs_repair);
  CHECK(f.get(late.name).error() == fat::error::reads_copy);
  CHECK(same(f.get("/near.bin"), pattern(2, 5000))); // its part of the table can be read
  CHECK(f.check().unreadable);
  CHECK(same(f.get(late.name), late.bytes)); // the check found the second table right
  {
    // The same for who says that a file may be damaged, without a check.
    fs reader(d);
    REQUIRE(reader.mount({.read_only = true, .from_copies = true}));
    CHECK(same(reader.get(late.name), late.bytes));
    CHECK(reader.vol.reads_copy());
  }
  d.dev.fail_reads(0, 0);
  REQUIRE(repair(f));
  REQUIRE(f.put("/next", photo_number(9).bytes));
  REQUIRE(f.unmount());
  expect_linux_finds_nothing(d);
}

TEST_CASE("fat unreadable: a camera that is switched off while it saves finds its photos again") {
  CHECK(sim::search(1000, switched_off_while_saving, card_with_photos(4400)));
}

TEST_CASE("fat unreadable: the same on a card with FAT32") {
  CHECK(sim::search(60, switched_off_while_saving, card_with_photos(fat32_blocks)));
}
