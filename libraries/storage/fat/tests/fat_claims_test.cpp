// fat: whose a cluster is when a repair finds two entries on it (`vtr/fat/check.hpp`): the
// entry that proves its clusters keeps them, wherever the two stand in the tree; one file under
// two names keeps one; two proofs that differ stop the repair before it changes anything.
#include "harness.hpp"

#include <vtr/core/endian.hpp>

#include <array>
#include <string>
#include <string_view>
#include <vector>

using namespace vtr;
using namespace vtr::fat::testing;

namespace {

struct content {
  std::string_view path;
  std::uint32_t seed, clusters;
};
// In directory order: /a and /z are the root's first and last entry, so damage to either
// meets a victim found after it and one found before it.
constexpr std::array<content, 4> contents{
    {{"/a", 1, 3}, {"/m", 2, 3}, {"/dir/in", 3, 2}, {"/z", 4, 3}}};

// A volume with those files, unmounted, whose entries and FAT the test edits.
struct volume_under_test {
  disk drive;
  fat::layout geo;
  std::uint32_t cb = 0;

  explicit volume_under_test(std::size_t blocks = fat16_blocks, fat::format_options how = {})
      : drive(blocks, false), geo(*format(drive, how)), cb(geo.cluster_bytes) {
    fs f(drive);
    REQUIRE(f.mount());
    for (const content& c : contents) {
      if (c.path == "/dir/in")
        REQUIRE(f.mkdir("/dir"));
      REQUIRE(f.put(c.path, bytes(c)));
    }
    REQUIRE(f.unmount());
  }
  std::vector<std::byte> bytes(const content& c) const {
    return pattern(c.seed, std::size_t{c.clusters} * cb - 7);
  }

  fat::entry_info stat(std::string_view path) {
    fs f(drive);
    REQUIRE(f.mount({.read_only = true}));
    const auto e = f.stat(path);
    REQUIRE(e);
    return *e;
  }
  std::uint32_t first(std::string_view path) { return stat(path).first_cluster; }
  std::byte* entry(std::string_view path) {
    const fat::entry_info e = stat(path);
    return drive.media.data() + std::size_t{e.where().lba} * 512 + e.where().offset;
  }
  static void claim(std::byte* entry, std::uint32_t first, std::uint32_t size) {
    store_le16(entry + 20, static_cast<std::uint16_t>(first >> 16));
    store_le16(entry + 26, static_cast<std::uint16_t>(first));
    store_le32(entry + 28, size);
  }
  std::uint32_t next(std::uint32_t c) const {
    const std::byte* fat = drive.media.data() + std::size_t{geo.reserved} * 512;
    return geo.type == fat::fat_type::fat32 ? load_le32(fat + c * 4uz) : load_le16(fat + c * 2uz);
  }
  void link(std::uint32_t c, std::uint32_t to) { // FAT16
    for (std::uint32_t k = 0; k < geo.num_fats; ++k)
      store_le16(drive.media.data() + (std::size_t{geo.reserved} + k * geo.fat_sectors) * 512 +
                     c * 2uz,
                 static_cast<std::uint16_t>(to));
  }

  fat::result<fat::check_report> repair_on(fs<>& f, fat::repair_report& fixed) {
    std::vector<std::uint64_t> bits(fat::repair_bitmap_words(f.vol.geometry()));
    return wait(drive.dev, fat::repair(f.vol, std::span(bits), &fixed));
  }
  // Repaired, and clean from a new mount.
  fat::repair_report repair() {
    fat::repair_report fixed;
    {
      fs f(drive);
      REQUIRE(f.mount());
      REQUIRE(repair_on(f, fixed));
      REQUIRE(f.unmount());
    }
    fs f(drive);
    REQUIRE(f.mount({.read_only = true}));
    expect_clean(f.check());
    CHECK_EQ(fixed.undecided, 0u);
    return fixed;
  }
  // The repair gives up, and the disk is as it was.
  void expect_undecided() {
    fs f(drive);
    REQUIRE(f.mount()); // sets the dirty flag
    CHECK(!f.vol.needs_repair());
    const auto before = drive.media;
    fat::repair_report fixed;
    const auto r = repair_on(f, fixed);
    REQUIRE(!r);
    CHECK(r.error() == fat::error::corrupt);
    CHECK(fixed.undecided >= 1u);
    CHECK(!fixed.changed());
    CHECK(drive.media == before);
    // It is known to be damaged now: no writes, and the next mount finds it dirty.
    CHECK(f.vol.needs_repair());
    CHECK(f.mkdir("/new").error() == fat::error::needs_repair);
    REQUIRE(f.unmount());
    fs again(drive);
    REQUIRE(again.mount({.read_only = true}));
    CHECK(again.vol.was_dirty());
  }
  // Every file but `damaged` is there, byte for byte.
  void expect_files(std::string_view damaged) {
    fs f(drive);
    REQUIRE(f.mount({.read_only = true}));
    for (const content& c : contents)
      if (c.path != damaged)
        CHECK(same(f.get(c.path), bytes(c)));
  }
};

} // namespace

TEST_CASE("fat: a file with a wrong first cluster takes no cluster of a sound one") {
  for (const std::string_view damaged : {"/a", "/z"}) { // found before its victim, and after
    volume_under_test v;
    v.claim(v.entry(damaged), v.next(v.first("/m")), 3 * v.cb); // two clusters are left there
    const auto fixed = v.repair();
    CHECK_EQ(fixed.first_clusters_cleared, 1u);
    v.expect_files(damaged);
    CHECK_EQ(v.stat(damaged).size, 0u);
  }
}

TEST_CASE("fat: a file whose chain runs into a sound one is cut before it") {
  for (const std::string_view damaged : {"/a", "/z"}) {
    volume_under_test v;
    v.link(v.first(damaged), v.first("/m"));
    const auto fixed = v.repair(); // its size needs three clusters, its chain has four
    CHECK_EQ(fixed.chains_cut, 1u);
    CHECK_EQ(fixed.sizes_cut, 1u);
    v.expect_files(damaged);
    CHECK_EQ(v.stat(damaged).size, v.cb);
  }
}

TEST_CASE("fat: of two names that make one claim the first found is kept") {
  volume_under_test v;
  v.claim(v.entry("/z"), v.first("/m"), v.stat("/m").size);
  CHECK_EQ(v.repair().first_clusters_cleared, 1u);
  v.expect_files("/z");
  CHECK_EQ(v.stat("/z").size, 0u);
}

TEST_CASE("fat: repair changes nothing when two entries prove one cluster") {
  for (const std::string_view damaged : {"/a", "/z"}) {
    { // the last two clusters of /m, with the size to match
      volume_under_test v;
      v.claim(v.entry(damaged), v.next(v.first("/m")), 2 * v.cb);
      v.expect_undecided();
      v.expect_files(damaged);
    }
    { // /m's first cluster, and as many as it has, but another size
      volume_under_test v;
      v.claim(v.entry(damaged), v.first("/m"), 3 * v.cb);
      v.expect_undecided();
      v.expect_files(damaged);
    }
    { // a directory's only cluster
      volume_under_test v;
      v.claim(v.entry(damaged), v.first("/dir"), 1);
      v.expect_undecided();
      v.expect_files(damaged);
    }
  }
}

TEST_CASE("fat: a directory proves its clusters by its own two first entries") {
  { // a file's entry made a directory's: no "." there, so the file keeps its clusters
    volume_under_test v;
    std::byte* a = v.entry("/a");
    v.claim(a, v.first("/m"), 0);
    a[11] = std::byte{fat::attr::directory};
    CHECK_EQ(v.repair().entries_removed, 1u);
    v.expect_files("/a");
  }
  { // the same, and the file's data has the right clusters where "." and ".." have them
    volume_under_test v;
    std::byte* a = v.entry("/a");
    const std::uint32_t m = v.first("/m");
    std::byte* data = v.drive.media.data() + v.geo.cluster_sector(m) * 512;
    store_le16(data + 26, static_cast<std::uint16_t>(m));
    store_le16(data + 32 + 26, 0);
    v.claim(a, m, 0);
    a[11] = std::byte{fat::attr::directory};
    CHECK_EQ(v.repair().entries_removed, 1u);
    CHECK_EQ(v.stat("/m").size, 3 * v.cb - 7);
  }
  { // an entry in /dir that names /dir itself: "." is right and ".." is not
    volume_under_test v;
    std::byte* in = v.entry("/dir/in");
    v.claim(in, v.first("/dir"), 0);
    in[11] = std::byte{fat::attr::directory};
    CHECK_EQ(v.repair().entries_removed, 1u);
    v.expect_files("/dir/in");
  }
  { // "." names another cluster: the directory gives its cluster to a file that proves it
    volume_under_test v;
    const std::uint32_t dir = v.first("/dir");
    store_le16(v.drive.media.data() + v.geo.cluster_sector(dir) * 512 + 26, 7);
    v.claim(v.entry("/z"), dir, 1);
    CHECK_EQ(v.repair().entries_removed, 1u);
    CHECK_EQ(v.first("/z"), dir);
  }
}

TEST_CASE("fat: a file in a directory that proves nothing gives way to one that does") {
  volume_under_test v;
  {
    fs f(v.drive);
    REQUIRE(f.mount());
    REQUIRE(f.mkdir("/late")); // the last directory of the root, walked before /dir
    REQUIRE(f.put("/late/x", pattern(9, 10)));
    REQUIRE(f.unmount());
  }
  // /late/x claims what /dir/in does, and would keep it if the first found did.
  v.claim(v.entry("/late/x"), v.first("/dir/in"), v.stat("/dir/in").size);
  std::byte* dots = v.drive.media.data() + v.geo.cluster_sector(v.first("/late")) * 512;
  store_le16(dots + 32 + 26, 7); // the wrong ".." stays, as the checker reports it
  fat::repair_report fixed;
  {
    fs f(v.drive);
    REQUIRE(f.mount());
    REQUIRE(v.repair_on(f, fixed));
    REQUIRE(f.unmount());
  }
  CHECK_EQ(fixed.undecided, 0u);
  CHECK_EQ(fixed.first_clusters_cleared, 1u);
  v.expect_files("");
  CHECK_EQ(v.stat("/late/x").size, 0u);
}

TEST_CASE("fat: repair refuses a bitmap that has room for check only") {
  volume_under_test v;
  fs f(v.drive);
  REQUIRE(f.mount());
  std::vector<std::uint64_t> bits(fat::repair_bitmap_words(v.geo) - 1);
  const auto r = wait(v.drive.dev, fat::repair(f.vol, std::span(bits)));
  REQUIRE(!r);
  CHECK(r.error() == fat::error::invalid_argument);
  CHECK(!f.vol.needs_repair()); // nothing was begun
}

TEST_CASE("fat: the FAT32 root keeps its chain against a file that proves it") {
  volume_under_test v(fat32_blocks, fat32_options());
  REQUIRE(v.geo.is_eoc(v.next(v.geo.root_cluster) & 0x0fffffff)); // one cluster
  v.claim(v.entry("/a"), v.geo.root_cluster, 1);
  CHECK_EQ(v.repair().first_clusters_cleared, 1u);
  v.expect_files("/a");
}

TEST_CASE("fat: more shared first clusters than a repair notes leave the volume as it was") {
  constexpr int noted = 8;
  for (const int pairs : {noted, noted + 1}) {
    volume_under_test v;
    {
      fs f(v.drive);
      REQUIRE(f.mount());
      for (int i = 0; i < 2 * pairs; ++i)
        REQUIRE(f.put("/dir/" + std::to_string(i), pattern(50, 9)));
      REQUIRE(f.unmount());
    }
    for (int i = 0; i < pairs; ++i)
      v.claim(v.entry("/dir/" + std::to_string(i)), v.first("/dir/" + std::to_string(pairs + i)),
              9);
    if (pairs == noted)
      CHECK_EQ(v.repair().first_clusters_cleared, static_cast<std::uint32_t>(noted));
    else
      v.expect_undecided();
    v.expect_files("");
  }
}
