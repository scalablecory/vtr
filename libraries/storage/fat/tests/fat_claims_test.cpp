// fat: whose a cluster is when a repair finds two entries on it (`vtr/fat/check.hpp`): the
// entry that proves its clusters keeps them, wherever the two stand in the tree; one file under
// two names keeps one; two proofs that differ stop the repair before it changes anything.
#include "harness.hpp"

#include <vtr/core/endian.hpp>

#include <algorithm>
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
  // The same with options; clean from a new mount, or the error.
  fat::result<fat::repair_report> settle(fat::repair_options how) {
    fat::repair_report fixed;
    {
      fs f(drive);
      REQUIRE(f.mount());
      std::vector<std::uint64_t> bits(fat::repair_bitmap_words(f.vol.geometry()));
      const auto r = wait(drive.dev, fat::repair(f.vol, std::span(bits), how, &fixed));
      CHECK_EQ(f.vol.needs_repair(), !r);
      REQUIRE(f.unmount());
      if (!r)
        return std::unexpected(r.error());
    }
    fs f(drive);
    REQUIRE(f.mount({.read_only = true}));
    CHECK(!f.vol.was_dirty());
    expect_clean(f.check());
    return fixed;
  }
  std::vector<std::byte> read(std::string_view path) {
    fs f(drive);
    REQUIRE(f.mount({.read_only = true}));
    return *f.get(path);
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

namespace {
using ways = fat::shared_clusters;

// What a torn entry can claim of another one's clusters, each a proof as good as the other's.
struct contest {
  const char* what;
  void (*make)(volume_under_test& v, std::string_view damaged);
};
constexpr std::array contests{
    contest{"the last two clusters of /m",
            [](volume_under_test& v, std::string_view at) {
              v.claim(v.entry(at), v.next(v.first("/m")), 2 * v.cb);
            }},
    contest{"/m's chain with another size",
            [](volume_under_test& v, std::string_view at) {
              v.claim(v.entry(at), v.first("/m"), 3 * v.cb);
            }},
    contest{"/m's chain and size",
            [](volume_under_test& v, std::string_view at) {
              v.claim(v.entry(at), v.first("/m"), v.stat("/m").size);
            }},
    contest{"a cluster of its own, then /m's chain",
            [](volume_under_test& v, std::string_view at) {
              const std::uint32_t own = v.first(at);
              v.link(own, v.first("/m"));
              v.claim(v.entry(at), own, 4 * v.cb - 1);
            }},
    contest{"a directory's only cluster",
            [](volume_under_test& v, std::string_view at) {
              v.claim(v.entry(at), v.first("/dir"), 20);
            }},
    contest{"a cluster of its own, then a directory's",
            [](volume_under_test& v, std::string_view at) {
              const std::uint32_t own = v.first(at);
              v.link(own, v.first("/dir"));
              v.claim(v.entry(at), own, 2 * v.cb);
            }},
};
} // namespace

TEST_CASE("fat: repair asked to copy keeps both entries that share clusters, byte for byte") {
  for (const contest& c : contests)
    for (const std::string_view damaged : {"/a", "/z"}) {
      volume_under_test v;
      c.make(v, damaged);
      const auto seen = v.read(damaged);
      std::array<fat::repair_note, 4> notes{};
      const auto fixed = v.settle({.on_shared = ways::copy, .notes = notes});
      REQUIRE(fixed);
      CHECK_EQ(fixed->files_copied, 1u);
      CHECK_EQ(fixed->undecided, 0u);
      CHECK_EQ(fixed->first_clusters_cleared, 0u);
      CHECK_EQ(fixed->notes, 1u);
      CHECK(notes[0].copied);
      v.expect_files(damaged);
      CHECK(same(v.read(damaged), seen));
      // The one found second was copied, or the file when the other is a directory.
      const bool with_dir = std::string_view(c.what).contains("directory");
      const auto copied = with_dir || damaged == "/z" ? v.stat(damaged) : v.stat("/m");
      CHECK_EQ(notes[0].size_before, copied.size);
      CHECK_EQ(notes[0].size_after, copied.size);
      CHECK_EQ(notes[0].entry.lba, copied.where().lba);
      CHECK_EQ(notes[0].entry.offset, copied.where().offset);
      CHECK(notes[0].name == copied.sname);
    }
}

TEST_CASE("fat: repair asked to empty makes one of two that share clusters an empty file") {
  for (const contest& c : contests)
    for (const std::string_view damaged : {"/a", "/z"}) {
      volume_under_test v;
      c.make(v, damaged);
      const auto seen = v.read(damaged);
      std::array<fat::repair_note, 4> notes{};
      const auto fixed = v.settle({.on_shared = ways::empty, .notes = notes});
      REQUIRE(fixed);
      CHECK_EQ(fixed->files_copied, 0u);
      CHECK_EQ(fixed->first_clusters_cleared, 1u);
      CHECK_EQ(fixed->notes, 1u);
      CHECK_EQ(notes[0].size_after, 0u);
      CHECK(!notes[0].copied);
      const bool with_dir = std::string_view(c.what).contains("directory");
      const std::string_view emptied = with_dir || damaged == "/z" ? damaged : "/m";
      CHECK_EQ(v.stat(emptied).size, 0u);
      CHECK_EQ(v.first(emptied), 0u);
      if (emptied == "/m")
        CHECK(same(v.read(damaged), seen));
      else
        v.expect_files(damaged);
    }
}

TEST_CASE("fat: a file is copied before a directory that runs into it is repaired") {
  for (const std::string_view file : {"/m", "/z"}) { // found before the directory, and after
    volume_under_test v;
    v.link(v.first("/dir"), v.first(file)); // its entries go on in the file's bytes
    std::byte* slots = v.drive.media.data() + v.geo.cluster_sector(v.first("/dir")) * 512;
    for (std::uint32_t at = 0; at < v.cb; at += 32)
      if (slots[at] == std::byte{0}) // no end before those
        slots[at] = std::byte{0xe5};
    const auto fixed = v.settle({.on_shared = ways::copy});
    REQUIRE(fixed);
    CHECK_EQ(fixed->files_copied, 1u);
    v.expect_files("");
  }
}

TEST_CASE("fat: a repair with options that refuses shared clusters is the plain one") {
  volume_under_test v;
  v.claim(v.entry("/a"), v.first("/m"), 3 * v.cb);
  const auto r = v.settle({});
  REQUIRE(!r);
  CHECK(r.error() == fat::error::corrupt);
  v.expect_files("/a");
}

TEST_CASE("fat: more files than a repair copies at a time are all copied") {
  volume_under_test v;
  constexpr int pairs = 20;
  {
    fs f(v.drive);
    REQUIRE(f.mount());
    for (int i = 0; i < 2 * pairs; ++i)
      REQUIRE(f.put("/dir/" + std::to_string(i), pattern(static_cast<std::uint32_t>(i), 90)));
    REQUIRE(f.unmount());
  }
  for (int i = 0; i < pairs; ++i)
    v.claim(v.entry("/dir/" + std::to_string(i)), v.first("/dir/" + std::to_string(pairs + i)),
            91u);
  std::array<fat::repair_note, 3> notes{}; // fewer than there are
  const auto fixed = v.settle({.on_shared = ways::copy, .notes = notes});
  REQUIRE(fixed);
  CHECK_EQ(fixed->files_copied, static_cast<std::uint32_t>(pairs));
  CHECK_EQ(fixed->notes, static_cast<std::uint32_t>(pairs));
  CHECK_EQ(notes[2].size_before, 90u);
  v.expect_files("");
  for (int i = 0; i < pairs; ++i) {
    const auto want = pattern(static_cast<std::uint32_t>(pairs + i), 90);
    CHECK(same(v.read("/dir/" + std::to_string(pairs + i)), want));
    const auto got = v.read("/dir/" + std::to_string(i));
    CHECK_EQ(got.size(), 91u);
    CHECK(std::equal(want.begin(), want.end(), got.begin()));
  }
}

TEST_CASE("fat: a copy for which there is no room leaves both files to read") {
  volume_under_test v;
  {
    fs f(v.drive);
    REQUIRE(f.mount());
    const std::uint32_t free = f.check().free_clusters;
    REQUIRE(f.put("/full", pattern(6, std::size_t{free - 1} * v.cb)));
    REQUIRE(f.unmount());
  }
  // The copy takes three clusters: there is one, and the two it had are lost ones.
  v.claim(v.entry("/dir/in"), v.first("/m"), 3 * v.cb);
  const auto seen = v.read("/dir/in");
  for (int time = 0; time < 2; ++time) { // the first leaves nothing the second trips over
    const auto r = v.settle({.on_shared = ways::copy});
    REQUIRE(!r);
    CHECK(r.error() == fat::error::no_space);
    CHECK(same(v.read("/dir/in"), seen));
    v.expect_files("/dir/in");
    fs f(v.drive);
    REQUIRE(f.mount({.read_only = true}));
    CHECK_EQ(f.check().free_clusters, 1u); // what the copy took is given back
  }
  const auto fixed = v.settle({.on_shared = ways::empty}); // it needs none
  REQUIRE(fixed);
  CHECK_EQ(v.stat("/dir/in").size, 0u);
  v.expect_files("/dir/in");
}

TEST_CASE("fat: a repair names each file whose chain was longer than its size") {
  for (const bool keep : {false, true}) {
    volume_under_test v;
    const auto whole = v.read("/m"), none = v.read("/a");
    store_le32(v.entry("/m") + 28, 5); // one cluster of three
    store_le32(v.entry("/a") + 28, 0); // none of three
    std::array<fat::repair_note, 4> notes{};
    const auto fixed = v.settle({.keep_tails = keep, .notes = notes});
    REQUIRE(fixed);
    CHECK_EQ(fixed->tails, 2u);
    CHECK_EQ(fixed->tail_bytes, 5u * v.cb);
    CHECK_EQ(fixed->tails_kept, keep ? 2u : 0u);
    CHECK_EQ(fixed->notes, 2u);
    const auto& of_a = notes[keep ? 1 : 0]; // to be kept, a file of size 0 is settled last
    const auto& of_m = notes[keep ? 0 : 1];
    CHECK(of_a.name == v.stat("/a").sname);
    CHECK_EQ(of_a.size_before, 0u);
    CHECK_EQ(of_a.tail_bytes, 3u * v.cb);
    CHECK(of_m.name == v.stat("/m").sname);
    CHECK_EQ(of_m.size_before, 5u);
    CHECK_EQ(of_m.tail_bytes, 2u * v.cb);
    CHECK_EQ(of_m.entry.lba, v.stat("/m").where().lba);
    const auto got = v.read("/m"), first = v.read("/a");
    CHECK_EQ(of_a.size_after, first.size());
    CHECK_EQ(of_m.size_after, got.size());
    CHECK_EQ(got.size(), keep ? std::size_t{3} * v.cb : 5u);
    CHECK_EQ(first.size(), keep ? std::size_t{3} * v.cb : 0u);
    CHECK(std::equal(got.begin(), got.begin() + 5, whole.begin()));
    if (keep) { // every byte that was synced, then the rest of the last cluster
      CHECK(std::equal(whole.begin(), whole.end(), got.begin()));
      CHECK(std::equal(none.begin(), none.end(), first.begin()));
    }
  }
}

// What a cut leaves of a new file and an append in one sync: the new entry, without a size yet,
// names a cluster of the other file, whose size is not the one of its longer chain.
TEST_CASE("fat: a file without a size takes no cluster of another one's tail") {
  for (const bool keep : {false, true})
    for (const std::uint32_t into : {0u, 1u}) { // its first cluster, or a later one
      volume_under_test v;
      const auto whole = v.bytes({"/m", 2, 3});
      const std::uint32_t first = v.first("/m");
      store_le32(v.entry("/m") + 28, 5);
      v.claim(v.entry("/a"), into == 0 ? first : v.next(first), 0);
      {
        fs f(v.drive);
        REQUIRE(f.mount({.read_only = true}));
        CHECK_EQ(f.check().cross_links, 0u); // without a size it has no claim
        CHECK_EQ(f.check().size_mismatches, 2u);
      }
      REQUIRE(v.settle({.keep_tails = keep}));
      CHECK_EQ(v.stat("/a").size, 0u);
      const auto got = v.read("/m");
      CHECK_EQ(got.size(), keep ? std::size_t{3} * v.cb : 5u);
      CHECK(std::equal(got.begin(), got.begin() + 5, whole.begin()));
      if (keep)
        CHECK(std::equal(whole.begin(), whole.end(), got.begin()));
    }
}

TEST_CASE("fat: more files without a size than a repair notes all keep their bytes") {
  volume_under_test v;
  constexpr int many = 20; // a repair settles eight at a time
  const auto name = [](int i) { return "/dir/" + std::to_string(i); };
  const auto bytes = [&](int i) { return pattern(static_cast<std::uint32_t>(i), v.cb); };
  {
    fs f(v.drive);
    REQUIRE(f.mount());
    for (int i = 0; i < many; ++i)
      REQUIRE(f.put(name(i), bytes(i)));
    REQUIRE(f.unmount());
  }
  for (int i = 0; i < many; ++i)
    store_le32(v.entry(name(i)) + 28, 0);
  const auto fixed = v.settle({.keep_tails = true});
  REQUIRE(fixed);
  CHECK_EQ(fixed->tails_kept, static_cast<std::uint32_t>(many));
  CHECK_EQ(fixed->notes, static_cast<std::uint32_t>(many));
  CHECK_EQ(fixed->clusters_freed, 0u);
  v.expect_files("");
  for (int i = 0; i < many; ++i)
    CHECK(same(v.read(name(i)), bytes(i)));
}

TEST_CASE("fat: the plain repair counts the tails that it cuts") {
  volume_under_test v;
  store_le32(v.entry("/m") + 28, 5);
  const auto fixed = v.repair();
  CHECK_EQ(fixed.tails, 1u);
  CHECK_EQ(fixed.tail_bytes, 2u * v.cb);
  CHECK_EQ(fixed.notes, 0u);
  CHECK_EQ(v.stat("/m").size, 5u);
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
