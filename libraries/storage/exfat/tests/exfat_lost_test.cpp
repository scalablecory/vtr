// A card that has lost a sector of its one FAT, or sector 0 and a sector of the map of free space
// together. mount_from_copies() reads the files that need nothing of the lost sector, and says of
// every other name that it cannot know; repair_from_copies() gives a whole card back when the rest
// of the disk is as the backup says, and else writes nothing.
#include "harness.hpp"

#include <string>
#include <vector>

namespace {
using namespace vtr;
using namespace vtr::exfat::testing;
using block::block_health;

constexpr std::size_t many = 30;

std::string name_of(std::size_t i) { return "Été à la mer " + std::to_string(100 + i) + ".jpg"; }
std::string in_capitals(std::size_t i) {
  return "ÉTÉ À LA MER " + std::to_string(100 + i) + ".JPG";
}
std::vector<std::byte> bytes_of(std::size_t i) {
  return pattern(static_cast<std::uint32_t>(i), 300);
}
std::vector<std::byte> film() { return pattern(7, 100 * 512); }

struct card {
  std::vector<std::byte> bytes;
  exfat::layout on;
  std::uint32_t directory = 0;                // the first cluster of the one with the many files
  std::vector<std::vector<std::uint64_t>> in; // of each of them: the sectors of its entries

  // Whether all of file `i`'s entries are in the directory's first cluster.
  [[nodiscard]] bool in_first_cluster(std::size_t i) const {
    const std::uint64_t from = on.cluster_sector(directory);
    for (const std::uint64_t lba : in[i])
      if (lba < from || lba >= from + on.sectors_per_cluster)
        return false;
    return true;
  }
};

// `path`: "" for the root, or a directory whose clusters are not in the root's FAT sector.
card make(std::size_t blocks, exfat::format_options as, const std::string& path) {
  disk d(blocks, false);
  REQUIRE(format(d, as));
  fs<> f(d);
  REQUIRE(f.mount());
  REQUIRE(f.put("/film.bin", film()));
  REQUIRE(f.put("/film 2.bin", film()));
  if (!path.empty())
    REQUIRE(f.mkdir(path));
  for (std::size_t i = 0; i < many; ++i)
    REQUIRE(f.put(path + "/" + name_of(i), bytes_of(i)));
  // One in two pieces, which only the FAT holds together.
  REQUIRE(f.put("/pieces.bin", pattern(8, 512)));
  REQUIRE(f.put("/between.bin", pattern(9, 512)));
  auto pieces = f.open("/pieces.bin");
  REQUIRE(pieces);
  REQUIRE(f.write(*pieces, 512, pattern(10, 40 * 512)));
  card made;
  made.on = f.vol.geometry();
  made.directory = path.empty() ? made.on.root_cluster : f.stat(path)->first_cluster;
  for (std::size_t i = 0; i < many; ++i) {
    const auto entry = f.stat(path + "/" + name_of(i));
    REQUIRE(entry);
    std::vector<std::uint64_t> sectors;
    for (std::uint8_t part = 0; part < entry->slot_count; ++part)
      sectors.push_back(entry->slots[part].lba);
    made.in.push_back(sectors);
  }
  REQUIRE(f.unmount());
  made.bytes = d.media;
  return made;
}

struct listing {
  std::size_t names = 0;
  std::uint32_t damaged = 0;
  exfat::error end = exfat::error::not_found;
};
listing list(fs<>& f, const std::string& path) {
  listing out;
  const auto handle = f.open(path.empty() ? "/" : path, {.write = false});
  REQUIRE(handle);
  exfat::dir_cursor place = f.vol.list(*handle);
  for (;; ++out.names) {
    const auto one = wait(f.drive.dev, f.vol.next(place));
    if (!one) {
      out.end = one.error();
      out.damaged = place.damaged;
      return out;
    }
  }
}

std::vector<block_health> healthy(std::size_t blocks) {
  return std::vector<block_health>(blocks, block_health::sound);
}

// The FAT sector that says how the directory goes on is lost, alone or together with sector 0.
void lose_the_chain(const card& of, const std::string& path, bool sector_0_too) {
  disk d(of.bytes, false);
  auto health = healthy(of.bytes.size() / 512);
  d.dev.torn_blocks_fail(health);
  health[static_cast<std::size_t>(of.on.fat_sector(of.directory))] = block_health::unreadable;
  if (sector_0_too)
    health[0] = block_health::unreadable;
  fs<> f(d);
  if (path.empty())
    CHECK(!f.mount({.read_only = true}));
  REQUIRE(f.mount_from_copies());
  CHECK_EQ(f.vol.reads_copy(), sector_0_too);
  std::size_t found = 0;
  for (std::size_t i = 0; i < many; ++i) {
    const auto got = f.get(path + "/" + in_capitals(i));
    CHECK_EQ(got.has_value(), of.in_first_cluster(i));
    found += got.has_value();
    if (got)
      CHECK(same(got, bytes_of(i)));
    else
      CHECK(got.error() == exfat::error::io);
  }
  CHECK(found != 0);
  const listing seen = list(f, path);
  CHECK(seen.end == exfat::error::not_found);
  CHECK_EQ(seen.damaged != 0, found != many);
  CHECK(f.stat(path + "/never there.jpg").error() ==
        (found != many ? exfat::error::io : exfat::error::not_found));
  if (!path.empty()) { // the root is whole
    CHECK(same(f.get("/film.bin"), film()));
    CHECK(f.stat("/never there.jpg").error() == exfat::error::not_found);
    CHECK_EQ(list(f, "").damaged, 0u);
  }
  CHECK(f.put("/new.txt", film()).error() == exfat::error::read_only);
  REQUIRE(f.unmount());
  if (path.empty() && sector_0_too) // there is no second FAT to mend it from
    CHECK(f.repair_from_copies().error() == exfat::error::io);
  CHECK(d.media == of.bytes);
}

// Sector 0 and one of the map of free space.
struct lost_both {
  explicit lost_both(const std::vector<std::byte>& bytes, std::uint64_t map_sector)
      : bad(bytes, false), health(healthy(bytes.size() / 512)) {
    bad.dev.torn_blocks_fail(health);
    health[0] = health[static_cast<std::size_t>(map_sector)] = block_health::unreadable;
  }
  disk bad;
  std::vector<block_health> health;
};

} // namespace

TEST_CASE("exfat lost: a root directory of one cluster needs nothing of its FAT sector") {
  const card of = make(mid_blocks, {.sectors_per_cluster = 16}, "");
  for (const bool sector_0_too : {false, true}) {
    lose_the_chain(of, "", sector_0_too);
    disk d(of.bytes, false);
    d.dev.fail_reads(of.on.fat_sector(of.directory), 1);
    fs<> f(d);
    REQUIRE(f.mount_from_copies());
    CHECK_EQ(list(f, "").names, many + 4);
    CHECK(same(f.get("/film.bin"), film()));
    CHECK(f.get("/pieces.bin").error() == exfat::error::io); // its bytes are not guessed
  }
}

TEST_CASE("exfat lost: without its FAT sector a directory ends behind its first cluster") {
  for (const bool sector_0_too : {false, true}) {
    lose_the_chain(make(mid_blocks, {.sectors_per_cluster = 2}, ""), "", sector_0_too);
    lose_the_chain(make(mid_blocks, {.sectors_per_cluster = 1}, "/pictures"), "/pictures",
                   sector_0_too);
  }
}

// Without the root's first sector the map of free space is not known, nor the table of letters.
TEST_CASE("exfat lost: sector 0 and the root's first sector do not take the other names") {
  const card of = make(mid_blocks, {.sectors_per_cluster = 16}, "");
  const std::uint64_t root = of.on.cluster_sector(of.directory);
  disk d(of.bytes, false);
  auto health = healthy(mid_blocks);
  d.dev.torn_blocks_fail(health);
  health[0] = health[static_cast<std::size_t>(root)] = block_health::unreadable;
  fs<> f(d);
  REQUIRE(f.mount_from_copies());
  CHECK(f.vol.reads_copy());
  std::size_t found = 0;
  for (std::size_t i = 0; i < many; ++i) {
    const auto got = f.get("/" + name_of(i));
    CHECK_EQ(got.has_value(), !std::ranges::contains(of.in[i], root));
    found += got.has_value();
    if (got)
      CHECK(same(got, bytes_of(i)));
    else
      CHECK(got.error() == exfat::error::io);
  }
  CHECK(found > many / 2);
  CHECK(wait(d.dev, f.vol.free_bytes()).has_value() == false);
  REQUIRE(f.unmount());
  CHECK(!f.repair_from_copies());
  CHECK(d.media == of.bytes);
}

// Behind a directory's end lies what whoever wrote it left there, as files that were deleted, whose
// clusters others have now. With the sector of the end lost nobody can tell them from files.
TEST_CASE("exfat lost: a name behind a lost end says that it may be a deleted file's") {
  disk d(small_blocks, false);
  REQUIRE(format(d, {.sectors_per_cluster = 4}));
  std::uint64_t first = 0;
  std::vector<std::size_t> gone;
  {
    fs<> f(d);
    REQUIRE(f.mount());
    REQUIRE(f.mkdir("/d"));
    for (const char* const path : {"/d/keep", "/d/old"})
      REQUIRE(f.put(path, bytes_of(1)));
    REQUIRE(f.mkdir("/d/sub"));
    REQUIRE(f.put("/d/sub/in", bytes_of(2)));
    for (const char* const path : {"/d/old", "/d/sub"}) {
      const auto entry = f.stat(path);
      REQUIRE(entry);
      for (std::uint8_t part = 0; part < entry->slot_count; ++part)
        gone.push_back(entry->slots[part].offset);
    }
    first = f.vol.geometry().cluster_sector(f.stat("/d")->first_cluster);
    REQUIRE(f.unmount());
  }
  // The first sector full, the end in the second, and what was deleted once in the third.
  std::byte* const at = &d.media[static_cast<std::size_t>(first) * 512];
  std::copy_n(at, 512, at + 1024);
  for (std::size_t slot = 0; slot < 512; slot += 32) {
    const bool is_old = std::ranges::contains(gone, slot);
    if (is_old || at[slot] == std::byte{0})
      at[slot] = std::byte{0x05}; // a file's entry that is not in use
    if (!is_old)
      at[1024 + slot] = std::byte{0x05};
  }
  auto health = healthy(small_blocks);
  d.dev.torn_blocks_fail(health);
  fs<> f(d);
  REQUIRE(f.mount({.read_only = true}));
  CHECK(!f.stat("/d/old"));
  CHECK_EQ(list(f, "/d").names, 1u);
  f.vol.abandon();
  health[static_cast<std::size_t>(first) + 1] = block_health::unreadable;
  REQUIRE(f.mount_from_copies());
  const auto dir = f.open("/d", {.write = false});
  REQUIRE(dir);
  CHECK(!dir->may_be_deleted);
  exfat::dir_cursor place = f.vol.list(*dir);
  for (const std::string_view name : {"keep", "old", "sub"}) {
    const auto one = wait(d.dev, f.vol.next(place));
    REQUIRE(one);
    CHECK_EQ(one->name_view(), name);
    CHECK_EQ(one->may_be_deleted, name != "keep");
    const auto found = f.stat("/d/" + std::string(name));
    REQUIRE(found);
    CHECK_EQ(found->may_be_deleted, one->may_be_deleted);
    CHECK_EQ(f.vol.handle(*one).may_be_deleted, one->may_be_deleted);
  }
  // Of a directory that may have been deleted, all.
  const auto sub = f.open("/d/sub", {.write = false});
  REQUIRE(sub);
  place = f.vol.list(*sub);
  const auto in = wait(d.dev, f.vol.next(place));
  REQUIRE(in);
  CHECK_EQ(in->name_view(), "in");
  CHECK(in->may_be_deleted);
  CHECK_EQ(place.damaged, 0u);
  CHECK(f.stat("/d/sub/in")->may_be_deleted);
}

unsigned requests_until_failure = 0;
void fail_that_one(device& on) {
  if (requests_until_failure != 0 && --requests_until_failure == 0)
    on.fail_next(1);
}
// A root that fills its clusters has no end mark: only the FAT says where it ends.
TEST_CASE("exfat lost: a read that fails once in the mount does not make a full root longer") {
  disk d(small_blocks, false);
  REQUIRE(format(d, {.sectors_per_cluster = 1}));
  {
    fs<> f(d);
    REQUIRE(f.mount());
    REQUIRE(f.put("/a name of sixteen", bytes_of(0))); // 4 entries, 3 of the volume's, 3 files of 3
    for (const char* const path : {"/1", "/2", "/3"})
      REQUIRE(f.put(path, bytes_of(0)));
    const std::uint64_t root = f.vol.geometry().cluster_sector(f.vol.geometry().root_cluster);
    REQUIRE(f.unmount());
    CHECK(d.media[static_cast<std::size_t>(root) * 512 + 512 - 32] != std::byte{0}); // it is full
  }
  unsigned failed = 0;
  for (unsigned at = 1; at < 60; ++at) {
    fs<> f(d);
    requests_until_failure = at;
    before_request = fail_that_one;
    const auto mounted = f.mount_from_copies();
    before_request = nullptr;
    if (requests_until_failure != 0)
      break;
    ++failed;
    REQUIRE(mounted);
    const listing seen = list(f, "");
    CHECK(seen.end == exfat::error::not_found);
    CHECK_EQ(seen.names, 4u);
    CHECK(f.stat("/nobody").error() == exfat::error::not_found);
    f.vol.abandon();
  }
  CHECK(failed > 3);
}

TEST_CASE("exfat lost: another card is no directory that ends") {
  const card of = make(mid_blocks, {.sectors_per_cluster = 1}, "/pictures");
  const card other = make(mid_blocks, {.sectors_per_cluster = 1, .serial = 99}, "/pictures");
  for (const bool sector_0_too : {false, true}) {
    disk d(of.bytes, false);
    auto health = healthy(mid_blocks);
    d.dev.torn_blocks_fail(health);
    if (sector_0_too)
      health[0] = block_health::unreadable;
    fs<> f(d);
    REQUIRE(f.mount_from_copies());
    std::ranges::copy(other.bytes, d.media.begin());
    health[static_cast<std::size_t>(of.on.fat_sector(of.directory))] = block_health::unreadable;
    CHECK(list(f, "/pictures").end == exfat::error::io);
  }
}

TEST_CASE("exfat lost: sector 0 and one of the map of free space are both made again") {
  const card of = make(mid_blocks, tiny_clusters(), "");
  const std::uint64_t map = of.on.cluster_sector(2);
  for (std::uint64_t sector = map; sector < map + 4; ++sector) {
    lost_both on(of.bytes, sector);
    fs<> f(on.bad);
    REQUIRE(f.repair_from_copies());
    for (std::size_t i = 0; i < many; ++i)
      CHECK(same(f.get("/" + name_of(i)), bytes_of(i)));
    CHECK(same(f.get("/film.bin"), film()));
    expect_clean(f.check());
    REQUIRE(f.unmount());
    CHECK(on.bad.media == of.bytes); // the map too is what it was
    REQUIRE(f.mount());
    CHECK(!f.vol.needs_repair());
  }
}

// With the map gone nothing says any more which clusters the backup's volume had in use, so the
// rest of the disk may not differ from it at all.
TEST_CASE("exfat lost: without the map nothing is written to a disk with another fault") {
  const card of = make(mid_blocks, {.sectors_per_cluster = 2}, "/pictures");
  const std::uint64_t map = of.on.cluster_sector(2);
  enum class fault : std::uint8_t { torn_entry, short_chain, map_of_another };
  for (const fault one : {fault::torn_entry, fault::short_chain, fault::map_of_another}) {
    auto bytes = of.bytes;
    if (one == fault::torn_entry) // a set whose checksum is wrong
      bytes[static_cast<std::size_t>(of.in[5][0]) * 512 + 2] ^= std::byte{1};
    if (one == fault::short_chain) {
      disk d(bytes, false);
      fs<> f(d);
      REQUIRE(f.mount({.read_only = true}));
      const auto pieces = f.stat("/pieces.bin");
      REQUIRE(pieces);
      const std::size_t entry = std::size_t{of.on.fat_offset} * 512 + pieces->first_cluster * 4u;
      store_le32(&bytes[entry], exfat::fat_eoc);
    }
    if (one == fault::map_of_another) // it can be read in part, and has only the volume's own
      std::fill_n(bytes.begin() + static_cast<std::ptrdiff_t>(map) * 512 + 1, 511, std::byte{0});
    lost_both on(bytes, one == fault::map_of_another ? map + 1 : map);
    fs<> f(on.bad);
    const auto mended = f.repair_from_copies();
    REQUIRE(!mended);
    CHECK(mended.error() == exfat::error::reads_copy);
    CHECK(on.bad.media == bytes);
    CHECK(!f.vol.mounted());
    REQUIRE(f.mount_from_copies()); // which still gives the files
    CHECK(same(f.get("/film.bin"), film()));
  }
}

TEST_CASE("exfat lost: with the map there, a set that a cut tore does not stop the repair") {
  const card of = make(mid_blocks, {.sectors_per_cluster = 2}, "/pictures");
  auto bytes = of.bytes;
  bytes[static_cast<std::size_t>(of.in[5][0]) * 512 + 2] ^= std::byte{1};
  disk d(bytes, false);
  auto health = healthy(mid_blocks);
  d.dev.torn_blocks_fail(health);
  health[0] = block_health::unreadable;
  fs<> f(d);
  REQUIRE(f.repair_from_copies());
  CHECK(same(f.get("/film.bin"), film()));
  expect_clean(f.check());
}

TEST_CASE("exfat lost: a map that stays bad is an error, and the files are still there") {
  const card of = make(mid_blocks, tiny_clusters(), "");
  disk d(of.bytes, false);
  d.dev.fail_reads(of.on.cluster_sector(2), 1);
  auto health = healthy(mid_blocks);
  d.dev.torn_blocks_fail(health);
  health[0] = block_health::unreadable;
  fs<> f(d);
  CHECK(f.repair_from_copies().error() == exfat::error::io);
  REQUIRE(f.mount_from_copies());
  CHECK(!f.vol.reads_copy()); // sector 0 is written again
  for (std::size_t i = 0; i < many; ++i)
    CHECK(same(f.get("/" + name_of(i)), bytes_of(i)));
}
