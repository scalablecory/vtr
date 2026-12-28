// A camera is switched off while it saves, and its card cannot read the sector that was being
// written then, as on a drive that checks each sector. sim::search looks for an evening after
// which the card does not open, has lost a photo that was called saved, or cannot take the next
// one. What must be there comes from what the camera was told: a photo counts when sync() has
// returned. Mirrored in libraries/storage/fat/tests/fat_unreadable_test.cpp: change both.
#include "harness.hpp"

#include <vtr/sim/search.hpp>

#include <string>
#include <vector>

namespace {
using namespace vtr;
using namespace vtr::exfat::testing;
using block::block_health;

struct photo {
  std::string name;
  std::vector<std::byte> bytes;
};
photo photo_number(unsigned n) {
  return {"/evening " + std::to_string(n) + ".jpg", pattern(n, 900 + 300 * n)};
}

// A card with two photos, unmounted.
std::vector<std::byte> card_with_photos() {
  disk d(small_blocks, false);
  REQUIRE(format(d));
  fs<> f(d);
  REQUIRE(f.mount());
  for (const unsigned n : {1u, 2u}) {
    const photo one = photo_number(n);
    REQUIRE(f.put(one.name, one.bytes));
  }
  REQUIRE(f.unmount());
  return d.media;
}

// What a sector is for, in the words of the story.
const char* use_of(const exfat::layout& on, std::uint64_t lba) {
  return lba < 12                                        ? "the first boot region"
         : lba < 24                                      ? "the second boot region"
         : lba < on.heap_offset                          ? "the table"
         : lba < on.heap_offset + on.sectors_per_cluster ? "the map of free space"
                                                         : "a directory or a file";
}

// Whether what cannot be read is none of the volume's: the map of free space ends inside its
// cluster, and nobody reads or writes the rest of that.
bool every_sector_can_be_read(const exfat::layout& on, std::span<const block_health> health) {
  const std::uint64_t map_end = on.heap_offset + (on.cluster_count + 4095) / 4096;
  for (std::uint64_t lba = 0; lba < health.size(); ++lba)
    if (health[lba] == block_health::unreadable &&
        (lba < map_end || lba >= on.heap_offset + on.sectors_per_cluster))
      return false;
  return true;
}

// Both boot regions say the same but for what may differ (3.1): the flags, and how full the
// volume is.
bool same_boot_regions(std::span<const std::byte> media) {
  for (std::size_t i = 0; i < 12 * 512; ++i)
    if (media[i] != media[12 * 512 + i] && i != 106 && i != 107 && i != 112)
      return false;
  return true;
}

// The card opens with the photos that were saved, takes the next one, and nothing is wrong then.
void goes_on(sim::trial& t, disk& d, std::vector<photo> saved) {
  {
    fs<> camera(d);
    const auto before = d.media;
    auto opened = camera.mount();
    if (!opened && opened.error() == exfat::error::reads_copy) {
      t.must(camera.mount_from_copies().has_value(), "the card can be read by its copy");
      for (const photo& one : saved)
        t.must(same(camera.get(one.name), one.bytes), "{} was saved and can be read", one.name);
      t.must(!camera.put("/too early.jpg", photo_number(8).bytes) && camera.unmount() &&
                 d.media == before,
             "nothing is written before the repair");
      const auto mended = camera.repair_from_copies();
      t.must(mended.has_value(), "the card is repaired: {}",
             mended ? "yes" : exfat::describe(mended.error()));
      opened = {};
    }
    t.must(opened.has_value(), "the card opens again: {}",
           opened ? "yes" : exfat::describe(opened.error()));
    for (const photo& one : saved)
      t.must(same(camera.get(one.name), one.bytes), "{} was saved and is there", one.name);
    if (camera.vol.needs_repair()) {
      t.must(!camera.put("/too early.jpg", photo_number(8).bytes) && d.media == before,
             "nothing is written before the repair");
      const auto mended = camera.repair();
      t.must(mended.has_value(), "the card is repaired: {}",
             mended ? "yes" : exfat::describe(mended.error()));
    }
    const photo next = photo_number(9);
    t.must(camera.put(next.name, next.bytes) && camera.sync(), "the next photo is saved");
    t.must((d.media[106] & std::byte{2}) != std::byte{0}, "the card says that it is in use");
    t.must(camera.unmount().has_value(), "the card is put away");
    saved.push_back(next);
  }
  t.must(d.media[112] == std::byte{0xff}, "the card does not say how full it was once");
  t.must(same_boot_regions(d.media), "both boot regions say the same");
  fs<> again(d);
  t.must(again.mount({.read_only = true}).has_value() && !again.vol.was_dirty() &&
             !again.vol.geometry().from_backup,
         "the card was put away properly");
  t.must(again.check().clean(), "nothing is wrong with the card");
  for (const photo& one : saved)
    t.must(same(again.get(one.name), one.bytes), "{} is there in the end", one.name);
}

// `card`: with two photos. The seed says during which write the camera is switched off.
void switched_off_while_saving(sim::trial& t, const std::vector<std::byte>& card,
                               std::uint32_t sector_blocks) {
  disk d(card);
  std::vector<block_health> health(card.size() / 512, block_health::sound);
  d.dev.torn_blocks_fail(health, sector_blocks);
  const auto layout = exfat::parse_boot_sector(card, 512, card.size() / 512).value();
  std::vector<photo> saved{photo_number(1), photo_number(2)};

  const std::uint64_t at = 1 + t.dice().below(16);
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
      files_can_be_read =
          files_can_be_read && lba < layout.heap_offset + layout.sectors_per_cluster;
    }
  if (!files_can_be_read)
    return; // README, "Known hazards": what stood in such a sector is gone
  goes_on(t, d, saved);
  t.must(every_sector_can_be_read(layout, health), "every sector can be read");
}

// A card whose first boot region is damaged, or cannot be read, is used from the second one, and
// the camera is switched off while it saves.
void switched_off_on_the_second_region(sim::trial& t, std::vector<std::byte> card) {
  const std::uint64_t which = t.dice().below(12);
  if (which != 0)
    card[which * 512 + 7] ^= std::byte{0x10};
  disk d(card);
  if (which == 0)
    d.dev.fail_reads(0, 1);
  t.note("sector {} of the card's first boot region is damaged, and the second one is used", which);
  std::vector<photo> saved{photo_number(1), photo_number(2)};
  {
    fs<> camera(d);
    const auto opened = camera.mount();
    t.must(!opened && opened.error() == exfat::error::reads_copy, "the card does not open unasked");
    const auto mended = camera.repair_from_copies();
    if (which == 0) {
      // Its sector stays bad: the camera shows the photos and says why it takes no new one.
      t.must(!mended && mended.error() == exfat::error::io, "the repair says that it failed");
      t.must(camera.mount_from_copies().has_value(), "the card can still be read");
      t.must(camera.vol.geometry().from_backup, "the second region is used");
      const auto refused = camera.put("/evening 3.jpg", photo_number(3).bytes);
      t.must(!refused && refused.error() == exfat::error::read_only, "no photo is taken");
      for (const photo& one : saved)
        t.must(same(camera.get(one.name), one.bytes), "{} can be read", one.name);
      return;
    }
    t.must(mended.has_value() && !camera.vol.geometry().from_backup, "the card is repaired");
    const photo third = photo_number(3);
    t.must(camera.put(third.name, third.bytes) && camera.sync(), "photo 3 is saved");
    saved.push_back(third);
    // One that is given up in the middle.
    d.dev.cut_power_after_writes(1 + t.dice().below(4), {.seed = t.dice().next()});
    (void)(camera.put("/evening 4.jpg", photo_number(4).bytes) && camera.sync());
  }
  if (d.dev.powered())
    d.dev.power_cut({.seed = t.dice().next()});
  t.note("the camera is switched off while it saves photo 4");
  d.dev.power_on();
  {
    fs<> camera(d);
    t.must(camera.mount({.read_only = true}).has_value(), "the card opens again");
    t.must(camera.vol.was_dirty(), "the card says that it was not put away properly");
  }
  goes_on(t, d, saved);
}

// Night after night the camera is switched off as it starts, while it repairs the card too.
void switched_off_during_the_repair(sim::trial& t, const std::vector<std::byte>& card,
                                    std::uint32_t sector_blocks) {
  disk d(card);
  std::vector<block_health> health(card.size() / 512, block_health::sound);
  d.dev.torn_blocks_fail(health, sector_blocks);
  for (int night = 1; night <= 4; ++night) {
    const std::uint64_t at = night == 1 ? 1 : 1 + t.dice().below(14);
    d.dev.cut_power_after_writes(at, {.seed = t.dice().next()});
    {
      fs<> camera(d);
      if (!camera.mount())
        (void)camera.repair_from_copies();
      else if (camera.vol.needs_repair())
        (void)camera.repair();
    }
    if (d.dev.powered())
      d.dev.power_cut({.seed = t.dice().next()});
    t.note("night {}: the camera is switched off as it starts, at write {}", night, at);
    d.dev.power_on();
  }
  goes_on(t, d, {photo_number(1), photo_number(2)});
  const auto layout = exfat::parse_boot_sector(card, 512, card.size() / 512).value();
  t.must(every_sector_can_be_read(layout, health), "every sector can be read");
}

} // namespace

TEST_CASE("exfat unreadable: a camera that is switched off while it saves finds its photos again") {
  CHECK(sim::search(300, switched_off_while_saving, card_with_photos(), 1u));
  CHECK(sim::search(300, switched_off_while_saving, card_with_photos(), 8u));
}

TEST_CASE("exfat unreadable: a card that is used from its second boot region says it is in use") {
  CHECK(sim::search(200, switched_off_on_the_second_region, card_with_photos()));
}

TEST_CASE("exfat unreadable: a map of free space that stays bad leaves the card to be read only") {
  disk d(card_with_photos());
  const auto layout = exfat::parse_boot_sector(d.media, 512, small_blocks).value();
  d.dev.fail_reads(layout.heap_offset, 1);
  fs<> camera(d);
  REQUIRE(camera.mount());
  CHECK(camera.vol.needs_repair());
  const auto mended = camera.repair();
  REQUIRE(!mended);
  CHECK(mended.error() == exfat::error::io);
  const photo next = photo_number(9);
  CHECK(camera.put(next.name, next.bytes).error() == exfat::error::needs_repair);
  for (const unsigned n : {1u, 2u})
    CHECK(same(camera.get(photo_number(n).name), photo_number(n).bytes));
  d.dev.fail_reads(0, 0);
  REQUIRE(camera.repair());
  REQUIRE(camera.put(next.name, next.bytes));
  REQUIRE(camera.unmount());
  fs<> again(d);
  REQUIRE(again.mount());
  CHECK(!again.vol.was_dirty());
  CHECK(again.check().clean());
}

TEST_CASE("exfat unreadable: what the second boot region cannot tell is refused, not guessed") {
  const auto card = card_with_photos();
  { // Neither region can be used: what is wrong is the disk, not that it is no exFAT.
    disk d(card);
    d.dev.fail_reads(0, 24);
    fs<> f(d);
    CHECK(f.mount().error() == exfat::error::io);
  }
  // Two tables: which one is in use only the first region says (3.1.13.1).
  auto two = card;
  two[12 * 512 + 110] = std::byte{2};
  std::uint32_t sum = 0;
  for (std::uint32_t i = 0; i < 11; ++i)
    sum = exfat::boot_checksum(sum, std::span(two).subspan((12 + i) * 512, 512), i);
  for (std::size_t at = 23 * 512; at < 24 * 512; at += 4)
    store_le32(two.data() + at, sum);
  disk d(two);
  d.dev.fail_reads(0, 1);
  fs<> f(d);
  CHECK(f.mount().error() == exfat::error::unsupported);
}

TEST_CASE("exfat unreadable: a camera that is switched off again while it repairs its card") {
  CHECK(sim::search(200, switched_off_during_the_repair, card_with_photos(), 1u));
  CHECK(sim::search(200, switched_off_during_the_repair, card_with_photos(), 8u));
}
