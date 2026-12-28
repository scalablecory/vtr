// mount_from_copies() on a disk that has lost a sector of a directory, which has no copy, or the
// same sector of both FATs: the files whose entries are elsewhere are found and read, and a name
// that is not found may be among what is lost, so that is io and never not_found. And what
// free_bytes() says when a sector of the FAT is lost.
#include "harness.hpp"

#include <algorithm>
#include <array>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace {
using namespace vtr;
using namespace vtr::fat::testing;

constexpr std::size_t many = 40;

std::string name_of(std::size_t i) {
  return i % 4 == 0 ? "PLAIN" + std::to_string(100 + i) + ".JPG"
                    : "Holiday picture " + std::to_string(100 + i) + ".jpg";
}
std::vector<std::byte> bytes_of(std::size_t i) {
  return pattern(static_cast<std::uint32_t>(i), 300);
}

// A card with files in `directory`, and what a look at its bytes says of that directory.
struct card {
  std::vector<std::byte> bytes;
  fat::layout on;
  std::vector<std::uint64_t> sectors;           // the directory's, in order
  std::vector<std::set<std::uint64_t>> name_in; // of each file: where its long name's parts are
  std::vector<std::uint64_t> entry_in;          // and its short entry
  std::uint64_t elsewhere_in = 0;               // that of /elsewhere.txt
};

std::uint32_t next_of(const card& c, std::uint32_t cluster) {
  return load_le32(&c.bytes[std::size_t{c.on.reserved} * 512 + std::size_t{cluster} * 4]);
}

card make(std::size_t blocks, fat::format_options as, const std::string& directory) {
  disk d(blocks, false);
  REQUIRE(format(d, as));
  fs<> f(d);
  REQUIRE(f.mount());
  if (directory != "/")
    REQUIRE(f.mkdir(directory));
  for (std::size_t i = 0; i < many; ++i)
    REQUIRE(f.put(directory + "/" + name_of(i), bytes_of(i)));
  REQUIRE(f.put("/elsewhere.txt", bytes_of(99)));
  card made;
  made.on = f.vol.geometry();
  made.elsewhere_in = f.stat("/elsewhere.txt")->where().lba;
  std::uint32_t cluster = made.on.root_cluster;
  for (std::size_t i = 0; i < many; ++i) {
    const auto entry = f.stat(directory + "/" + name_of(i));
    REQUIRE(entry);
    std::set<std::uint64_t> parts;
    for (std::uint8_t part = 0; part + 1 < entry->slot_count; ++part)
      parts.insert(entry->slots[part].lba);
    made.name_in.push_back(parts);
    made.entry_in.push_back(entry->where().lba);
  }
  if (directory != "/")
    cluster = f.stat(directory)->first_cluster;
  REQUIRE(f.unmount());
  made.bytes = d.media;
  if (made.on.type == fat::fat_type::fat32) {
    for (; made.on.valid_cluster(cluster); cluster = next_of(made, cluster))
      for (std::uint32_t i = 0; i < made.on.sectors_per_cluster; ++i)
        made.sectors.push_back(made.on.cluster_sector(cluster) + i);
  } else {
    for (std::uint32_t i = 0; i < made.on.root_sectors; ++i)
      made.sectors.push_back(made.on.root_start + i);
  }
  // Up to the end mark: what is lost behind it nobody misses.
  const auto ends = [&](std::uint64_t lba) {
    for (std::size_t at = 0; at < 512; at += 32)
      if (made.bytes[static_cast<std::size_t>(lba) * 512 + at] == std::byte{0})
        return true;
    return false;
  };
  made.sectors.erase(std::next(std::ranges::find_if(made.sectors, ends)), made.sectors.end());
  return made;
}

struct listing {
  std::vector<std::string> names;
  std::uint32_t damaged = 0;
  fat::error end = fat::error::not_found;
};
listing list(fs<>& f, const std::string& directory) {
  listing out;
  const auto handle = f.open(directory, {.write = false});
  REQUIRE(handle);
  fat::dir_cursor place = f.vol.list(*handle);
  for (;;) {
    const auto one = wait(f.drive.dev, f.vol.next(place));
    if (!one) {
      out.end = one.error();
      out.damaged = place.damaged;
      return out;
    }
    out.names.emplace_back(one->name_view());
  }
}

void lose_each_sector(const card& of, const std::string& directory) {
  REQUIRE(of.sectors.size() >= 4);
  for (const std::uint64_t lost : of.sectors) {
    disk d(of.bytes, false);
    fs<> f(d);
    d.dev.fail_reads(lost, 1);
    // An ordinary mount passes over nothing.
    if (f.mount({.read_only = true})) {
      CHECK(f.stat(directory + "/never there.jpg").error() == fat::error::io);
      CHECK(list(f, directory).end == fat::error::io);
      f.vol.abandon();
    }
    REQUIRE(f.mount_from_copies());
    std::size_t listed = 0;
    for (std::size_t i = 0; i < many; ++i) {
      const bool there = of.entry_in[i] != lost;
      const bool named = there && !of.name_in[i].contains(lost);
      listed += there;
      const auto got = f.get(directory + "/" + name_of(i));
      CHECK_EQ(got.has_value(), named);
      if (got)
        CHECK(same(got, bytes_of(i)));
      else
        CHECK(got.error() == fat::error::io);
    }
    CHECK(f.stat(directory + "/never there.jpg").error() == fat::error::io);
    const listing seen = list(f, directory);
    CHECK(seen.end == fat::error::not_found);
    CHECK(seen.damaged != 0);
    // A file that lost only its long name is there by its short one.
    CHECK_EQ(seen.names.size(), listed + (directory == "/" && of.elsewhere_in != lost));
    for (const std::string& name : seen.names)
      CHECK(f.get(directory + "/" + name).has_value());
    // Another directory is whole.
    if (directory != "/") {
      CHECK(same(f.get("/elsewhere.txt"), bytes_of(99)));
      CHECK(f.stat("/never there.jpg").error() == fat::error::not_found);
      CHECK_EQ(list(f, "/").damaged, 0u);
    }
    CHECK(f.put(directory + "/new.txt", bytes_of(1)).error() == fat::error::read_only);
    CHECK(d.media == of.bytes);
  }
}

} // namespace

TEST_CASE("fat lost directory: a lost sector takes the entries in it and no others") {
  lose_each_sector(make(fat12_blocks, {}, "/"), "/");
  lose_each_sector(make(fat16_blocks, {}, "/"), "/");
  for (const std::uint32_t sectors_per_cluster : {1u, 2u}) {
    auto as = fat32_options();
    as.sectors_per_cluster = sectors_per_cluster;
    const std::size_t blocks = fat32_blocks * sectors_per_cluster;
    lose_each_sector(make(blocks, as, "/"), "/");
    lose_each_sector(make(blocks, as, "/pictures"), "/pictures");
  }
}

// Behind the first cluster of a directory nobody can say how it goes on.
// A long name is held against its short entry by a sum of 8 bits, which another file's can equal.
TEST_CASE("fat lost directory: a name in front of the lost sector is not the file's behind it") {
  disk d(fat12_blocks, false);
  REQUIRE(format(d, {}));
  fs<> f(d);
  REQUIRE(f.mount());
  REQUIRE(f.put("/One picture.jpg", bytes_of(1)));
  const auto entry = f.stat("/One picture.jpg");
  REQUIRE(entry);
  REQUIRE(entry->slot_count == 3); // two parts of its name
  const auto from = static_cast<std::size_t>(entry->slots[0].lba) * 512 + entry->slots[0].offset;
  const std::uint64_t root = f.vol.geometry().root_start;
  REQUIRE(f.unmount());
  std::array<std::byte, 96> set{};
  std::copy_n(d.media.begin() + static_cast<std::ptrdiff_t>(from), set.size(), set.begin());
  // The name ends the first sector, and the short entry begins the third.
  const auto at = static_cast<std::ptrdiff_t>(root) * 512;
  for (std::ptrdiff_t slot = 0; slot < 32; ++slot)
    d.media[static_cast<std::size_t>(at + slot * 32)] = std::byte{0xe5};
  std::copy_n(set.begin(), 64, d.media.begin() + at + 512 - 64);
  std::copy_n(set.begin() + 64, 32, d.media.begin() + at + 1024);
  d.dev.fail_reads(root + 1, 1);
  REQUIRE(f.mount_from_copies());
  const listing seen = list(f, "/");
  REQUIRE(seen.names.size() == 1);
  CHECK(seen.names[0] != "One picture.jpg");
  CHECK(same(f.get("/" + seen.names[0]), bytes_of(1)));
  CHECK(f.stat("/One picture.jpg").error() == fat::error::io);
}

TEST_CASE("fat lost directory: with its place lost in both FATs a directory ends, and says so") {
  const card of = make(fat32_blocks, fat32_options(), "/pictures");
  disk d(of.bytes, false);
  fs<> f(d);
  d.dev.fail_reads(of.on.reserved, 1);
  REQUIRE(f.mount_from_copies());
  CHECK_EQ(list(f, "/pictures").damaged, 0u); // the second FAT has it
  CHECK(f.vol.reads_copy());
  f.vol.abandon();
  std::vector<block::block_health> health(fat32_blocks, block::block_health::sound);
  health[of.on.reserved] = health[of.on.reserved + of.on.fat_sectors] =
      block::block_health::unreadable;
  d.dev.fail_reads(0, 0);
  d.dev.torn_blocks_fail(health);
  REQUIRE(f.mount_from_copies());
  const listing seen = list(f, "/pictures");
  CHECK(seen.end == fat::error::not_found);
  CHECK(seen.damaged != 0);
  std::size_t in_first = 0;
  for (std::size_t i = 0; i < many; ++i) {
    const bool first = of.entry_in[i] == of.sectors[0];
    in_first += first;
    const auto got = f.get("/pictures/" + name_of(i));
    CHECK_EQ(got.has_value(), first); // of one cluster, so the FAT is not asked
    if (got)
      CHECK(same(got, bytes_of(i)));
    else
      CHECK(got.error() == fat::error::io);
  }
  CHECK(in_first != 0);
  CHECK_EQ(seen.names.size(), in_first);
}

// Behind a directory's end lies what whoever wrote it left there, as files that were deleted, whose
// clusters others have now. With the sector of the end lost nobody can tell them from files.
TEST_CASE("fat lost directory: a name behind a lost end says that it may be a deleted file's") {
  disk d(fat32_blocks, false);
  auto how = fat32_options();
  how.sectors_per_cluster = 4;
  how.type = fat::format_options::type_choice::automatic;
  REQUIRE(format(d, how));
  std::uint64_t first = 0;
  std::vector<std::size_t> gone;
  {
    fs<> f(d);
    REQUIRE(f.mount());
    REQUIRE(f.mkdir("/D"));
    for (const char* const path : {"/D/KEEP.JPG", "/D/OLD.JPG"})
      REQUIRE(f.put(path, bytes_of(1)));
    REQUIRE(f.mkdir("/D/SUB"));
    REQUIRE(f.put("/D/SUB/IN.JPG", bytes_of(2)));
    for (const char* const path : {"/D/OLD.JPG", "/D/SUB"})
      gone.push_back(static_cast<std::size_t>(f.stat(path)->where().offset));
    first = f.vol.geometry().cluster_sector(f.stat("/D")->first_cluster);
    REQUIRE(f.unmount());
  }
  // The first sector full, the end in the second, and what was deleted once in the third.
  std::byte* const at = &d.media[static_cast<std::size_t>(first) * 512];
  std::copy_n(at, 512, at + 1024);
  for (std::size_t slot = 0; slot < 512; slot += 32) {
    const bool is_old = std::ranges::contains(gone, slot);
    if (is_old || at[slot] == std::byte{0})
      at[slot] = std::byte{0xe5};
    if (!is_old)
      at[1024 + slot] = std::byte{0xe5};
  }
  std::vector<block::block_health> health(fat32_blocks, block::block_health::sound);
  d.dev.torn_blocks_fail(health);
  fs<> f(d);
  REQUIRE(f.mount({.read_only = true}));
  CHECK(!f.stat("/D/OLD.JPG"));
  CHECK_EQ(list(f, "/D").names.size(), 1u);
  f.vol.abandon();
  health[static_cast<std::size_t>(first) + 1] = block::block_health::unreadable;
  REQUIRE(f.mount_from_copies());
  const auto dir = f.open("/D", {.write = false});
  REQUIRE(dir);
  CHECK(!dir->may_be_deleted);
  fat::dir_cursor place = f.vol.list(*dir);
  for (const std::string_view name : {"KEEP.JPG", "OLD.JPG", "SUB"}) {
    const auto one = wait(d.dev, f.vol.next(place));
    REQUIRE(one);
    CHECK_EQ(one->name_view(), name);
    CHECK_EQ(one->may_be_deleted, name != "KEEP.JPG");
    const auto found = f.stat("/D/" + std::string(name));
    REQUIRE(found);
    CHECK_EQ(found->may_be_deleted, one->may_be_deleted);
    CHECK_EQ(f.vol.handle(*one).may_be_deleted, one->may_be_deleted);
  }
  // Of a directory that may have been deleted, all.
  const auto sub = f.open("/D/SUB", {.write = false});
  REQUIRE(sub);
  place = f.vol.list(*sub);
  const auto in = wait(d.dev, f.vol.next(place));
  REQUIRE(in);
  CHECK_EQ(in->name_view(), "IN.JPG");
  CHECK(in->may_be_deleted);
  CHECK_EQ(place.damaged, 0u);
  CHECK(f.stat("/D/SUB/IN.JPG")->may_be_deleted);
}

// The disk is gone, or another one is in its place: that is no directory with a hole in it.
TEST_CASE("fat lost directory: nothing is passed over when the disk does not answer") {
  const card of = make(fat32_blocks, fat32_options(), "/pictures");
  auto as = fat32_options();
  as.volume_id = of.on.volume_id + 1;
  const card other = make(fat32_blocks, as, "/pictures");
  for (const bool another : {false, true}) {
    disk d(of.bytes, false);
    fs<> f(d);
    REQUIRE(f.mount_from_copies());
    REQUIRE(f.stat("/pictures"));
    if (another) {
      std::ranges::copy(other.bytes, d.media.begin());
      d.dev.fail_reads(of.sectors[1], 1);
    } else {
      d.dev.fail_reads(0, fat32_blocks);
    }
    const auto gone = f.stat("/pictures/never there.jpg");
    CHECK(gone.error() == fat::error::io);
    const listing seen = list(f, "/pictures");
    CHECK(seen.end == fat::error::io);
    CHECK_EQ(seen.damaged, 0u);
  }
}

TEST_CASE("fat lost directory: sector 0 may be lost too") {
  const card of = make(fat32_blocks, fat32_options(), "/pictures");
  disk d(of.bytes, false);
  std::vector<block::block_health> health(fat32_blocks, block::block_health::sound);
  health[0] = health[of.sectors[1]] = block::block_health::unreadable;
  d.dev.torn_blocks_fail(health);
  fs<> f(d);
  REQUIRE(f.mount_from_copies());
  const listing seen = list(f, "/pictures");
  CHECK(seen.end == fat::error::not_found);
  CHECK(seen.damaged != 0);
  CHECK(seen.names.size() > many / 2);
}

// Who writes gets no number from a copy; who only reads hears that there is one; and who has asked
// for the copies gets it.
TEST_CASE("fat lost directory: the free space with a sector of the FAT that cannot be read") {
  const card of = make(fat32_blocks, fat32_options(), "/pictures");
  alignas(4096) static std::array<std::byte, 16 * 512> large;
  std::uint64_t right = 0;
  {
    disk d(of.bytes, false);
    fs<> f(d);
    REQUIRE(f.mount({.read_only = true}));
    right = wait(d.dev, f.vol.free_bytes()).value();
  }
  for (const bool in_runs : {false, true})
    for (const std::uint32_t lost : {0u, 5u, (of.on.cluster_count + 1) / 128}) {
      const std::span<std::byte> memory = in_runs ? std::span(large) : std::span<std::byte>{};
      disk d(of.bytes, false);
      fs<> f(d);
      if (lost != 0) { // with the first one lost the volume takes no writes
        REQUIRE(f.mount());
        d.dev.fail_reads(of.on.reserved + lost, 1);
        CHECK(wait(d.dev, f.vol.free_bytes(memory)).error() == fat::error::io);
        d.dev.fail_reads(0, 0);
        CHECK_EQ(wait(d.dev, f.vol.free_bytes(memory)).value(), right);
        REQUIRE(f.unmount());
      }
      d.dev.fail_reads(of.on.reserved + lost, 1);
      REQUIRE(f.mount({.read_only = true}));
      CHECK(wait(d.dev, f.vol.free_bytes(memory)).error() == fat::error::reads_copy);
      CHECK(f.vol.reads_copy());
      f.vol.abandon();
      REQUIRE(f.mount_from_copies());
      const auto by_copy = wait(d.dev, f.vol.free_bytes(memory));
      REQUIRE(by_copy);
      CHECK_EQ(*by_copy, right);
      CHECK(f.vol.reads_copy());
      f.vol.abandon();
      // Lost in both: nobody knows.
      std::vector<block::block_health> health(fat32_blocks, block::block_health::sound);
      health[of.on.reserved + lost] = health[of.on.reserved + of.on.fat_sectors + lost] =
          block::block_health::unreadable;
      d.dev.fail_reads(0, 0);
      d.dev.torn_blocks_fail(health);
      REQUIRE(f.mount_from_copies());
      CHECK(wait(d.dev, f.vol.free_bytes(memory)).error() == fat::error::io);
    }
}
