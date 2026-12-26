// exfat's checker and repair: each kind of damage check() counts, and repair() leaving a
// volume check() finds clean from a new mount; which secondary entries belong to a set and
// which are orphans; a system cluster the bitmap calls free; and reads of a corrupt volume
// ending with corrupt, never a hang or a wrapped cluster.
#include "harness.hpp"
#include "host_tools.hpp"

#include <vtr/core/endian.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace vtr;
using namespace vtr::exfat::testing;

namespace {
// A volume with a contiguous file, a chained file and a directory, unmounted.
struct damaged {
  damaged() : drive(small_blocks) {
    REQUIRE(format(drive, tiny_clusters()));
    fs f(drive);
    REQUIRE(f.mount());
    cb = f.vol.geometry().cluster_bytes;
    geo = f.vol.geometry();
    REQUIRE(f.put("/contig", pattern(1, 3 * cb)));
    auto a = f.create("/chain");
    REQUIRE(a);
    REQUIRE(f.write(*a, 0, pattern(2, cb)));
    REQUIRE(f.put("/spacer", pattern(3, cb)));
    REQUIRE(f.write(*a, cb, pattern(4, 2 * cb))); // now a chain
    REQUIRE(f.mkdir("/dir"));
    REQUIRE(f.put("/dir/inner", text("i")));
    contig = *f.stat("/contig");
    chain = *f.stat("/chain");
    REQUIRE(!chain.contiguous);
    expect_clean(f.check());
    REQUIRE(f.unmount());
  }
  exfat::check_report check() {
    disk copy(drive.media);
    fs f(copy);
    REQUIRE(f.mount({.read_only = true}));
    return f.check();
  }
  // Repairs a copy, then checks it again from a new mount (what the repair made durable).
  exfat::check_report repaired(exfat::repair_report* out = nullptr) {
    disk copy(drive.media);
    {
      fs f(copy);
      REQUIRE(f.mount());
      REQUIRE(f.repair(out));
      REQUIRE(f.unmount());
    }
    fs f(copy);
    REQUIRE(f.mount({.read_only = true}));
    return f.check();
  }
  std::size_t bitmap_byte(std::uint32_t c) const {
    return static_cast<std::size_t>(geo.cluster_sector(2)) * 512 + (c - 2) / 8;
  }
  void set_bit(std::uint32_t c, bool on) {
    auto& b = drive.media[bitmap_byte(c)];
    const auto m = std::byte{static_cast<std::uint8_t>(1u << ((c - 2) % 8))};
    b = on ? (b | m) : (b & ~m);
  }
  void reseal(const exfat::entry_info& e) { // recompute the set checksum after a patch
    std::vector<std::byte> set(std::size_t{e.slot_count} * 32);
    for (std::uint8_t k = 0; k < e.slot_count; ++k)
      std::memcpy(set.data() + 32 * k, drive.media.data() + entry_offset(e, k), 32);
    store_le16(drive.media.data() + entry_offset(e) + 2, exfat::set_checksum(set));
  }
  disk drive;           // the volume's disk, edited by each case
  std::uint32_t cb = 0; // cluster bytes
  exfat::layout geo;    // the volume's geometry
  exfat::entry_info contig, chain;
  // Byte offset of entry `k` of the root's one cluster (16 entries: the label, bitmap and
  // up-case entries, four three-entry sets, one free).
  std::size_t root_slot(std::size_t k) const {
    return static_cast<std::size_t>(geo.cluster_sector(geo.root_cluster)) * 512 + 32 * k;
  }
};
} // namespace

// Each kind of damage: what check() counts, and that repair() leaves a volume check() finds
// clean (from a new mount: the repair is durable).
TEST_CASE("exfat: the checker finds each kind of damage, and repair fixes it") {
  {
    damaged v;
    expect_clean(v.check());
    exfat::repair_report fixed;
    expect_clean(v.repaired(&fixed));
    CHECK(!fixed.changed()); // nothing to do on a clean volume
  }
  { // a cluster the bitmap marks that nothing uses
    damaged v;
    v.set_bit(v.geo.cluster_count, true);
    CHECK_EQ(v.check().lost_clusters, 1u);
    exfat::repair_report fixed;
    expect_clean(v.repaired(&fixed));
    CHECK_EQ(fixed.clusters_freed, 1u);
  }
  { // a file's cluster the bitmap calls free
    damaged v;
    v.set_bit(v.contig.first_cluster + 1, false);
    CHECK_EQ(v.check().unallocated_in_use, 1u);
    exfat::repair_report fixed;
    expect_clean(v.repaired(&fixed));
    CHECK_EQ(fixed.bits_set, 1u);
  }
  { // a set checksum that does not match
    damaged v;
    v.drive.media[entry_offset(v.contig, 2) + 2] ^= std::byte{1};
    const auto r = v.check();
    CHECK_EQ(r.bad_sets, 1u);
    CHECK_EQ(r.lost_clusters, 3u); // its clusters are reached by nothing now
    exfat::repair_report fixed;
    expect_clean(v.repaired(&fixed));
    CHECK_EQ(fixed.broken_removed, 1u);
    CHECK_EQ(fixed.clusters_freed, 3u);
  }
  { // a name hash that does not match
    damaged v;
    v.drive.media[entry_offset(v.contig, 1) + 4] ^= std::byte{1};
    v.reseal(v.contig);
    CHECK_EQ(v.check().bad_hashes, 1u);
    expect_clean(v.repaired());
  }
  { // two sets with the same first cluster, lengths and flags, as a cut rename leaves them:
    // one file, two names. Removing either frees what the other uses, so it is a cross-link.
    damaged v;
    store_le32(v.drive.media.data() + entry_offset(v.chain, 1) + 20, v.contig.first_cluster);
    v.drive.media[entry_offset(v.chain, 1) + 1] = std::byte{3};
    v.reseal(v.chain);
    CHECK_EQ(v.check().cross_links, 1u);
    exfat::repair_report fixed;
    expect_clean(v.repaired(&fixed));
    CHECK_EQ(fixed.sets_removed, 1u); // the second set goes; the first keeps the clusters
  }
  { // a chain longer than the data length
    damaged v;
    store_le64(v.drive.media.data() + entry_offset(v.chain, 1) + 24, v.cb + 1);
    store_le64(v.drive.media.data() + entry_offset(v.chain, 1) + 8, v.cb + 1);
    v.reseal(v.chain);
    CHECK_EQ(v.check().size_mismatches, 1u);
    exfat::repair_report fixed;
    expect_clean(v.repaired(&fixed));
    CHECK_EQ(fixed.chains_cut, 1u);
  }
  { // a chain that runs into a cluster out of range
    damaged v;
    const std::size_t fat = static_cast<std::size_t>(v.geo.fat_offset) * 512;
    store_le32(v.drive.media.data() + fat + 4 * std::size_t{v.chain.first_cluster}, 0xfffffff0u);
    CHECK_EQ(v.check().bad_chains, 1u);
    exfat::repair_report fixed;
    expect_clean(v.repaired(&fixed));
    CHECK_EQ(fixed.sets_rewritten, 1u); // the length cut to the one cluster there is
  }
  { // a valid data length past the data length
    damaged v;
    store_le64(v.drive.media.data() + entry_offset(v.contig, 1) + 8, 4 * v.cb);
    v.reseal(v.contig);
    CHECK_EQ(v.check().size_mismatches, 1u);
    expect_clean(v.repaired());
  }
  { // a secondary entry outside any set
    damaged v;
    v.drive.media[entry_offset(v.contig, 0)] = std::byte{0x05}; // the file entry deleted
    const auto r = v.check();
    CHECK(r.orphan_entries >= 2);
    expect_clean(v.repaired());
  }
}

namespace {
// Sets the data length and the valid data length of `e`.
void set_lengths(damaged& v, const exfat::entry_info& e, std::uint64_t size, std::uint64_t valid) {
  store_le64(v.drive.media.data() + entry_offset(e, 1) + 24, size);
  store_le64(v.drive.media.data() + entry_offset(e, 1) + 8, valid);
  v.reseal(e);
}
// Repairs v's medium (through a disk of its own: v.drive's device has its own copy).
exfat::result<exfat::check_report> repair_in_place(damaged& v, exfat::repair_report& fixed) {
  disk copy(v.drive.media);
  fs f(copy);
  REQUIRE(f.mount());
  auto r = f.repair(&fixed);
  REQUIRE(f.unmount());
  v.drive.media = copy.media;
  return r;
}
} // namespace

// The length of a file is damaged, its clusters are not: a repair keeps them. Lengths just
// past the volume, and up to the last cluster of 2^64 (whose cluster count must not wrap).
TEST_CASE("exfat: repair shortens a file whose length is past the volume, and keeps its data") {
  for (const bool chained : {true, false}) {
    for (const bool wraps : {false, true}) {
      damaged v;
      const exfat::entry_info& e = chained ? v.chain : v.contig;
      const std::uint64_t size =
          wraps ? ~std::uint64_t{0} : (std::uint64_t{v.geo.cluster_count} + 1) * v.cb;
      // A chain says where the file ends, whatever the valid length; else that does.
      set_lengths(v, e, size, chained ? size : 2 * v.cb + 1);
      CHECK_EQ(v.check().size_mismatches, 1u);
      exfat::repair_report fixed;
      REQUIRE(repair_in_place(v, fixed));
      CHECK_EQ(fixed.sets_removed, 0u);
      CHECK_EQ(fixed.sets_rewritten, 1u);
      CHECK_EQ(fixed.clusters_freed, 0u);
      expect_clean(v.check());
      disk copy(v.drive.media);
      fs f(copy);
      REQUIRE(f.mount({.read_only = true}));
      auto data = chained ? pattern(2, v.cb) : pattern(1, 3 * v.cb);
      if (chained) {
        const auto rest = pattern(4, 2 * v.cb);
        data.insert(data.end(), rest.begin(), rest.end());
      } else { // past the valid length a file reads as zeros
        std::fill(data.begin() + static_cast<std::ptrdiff_t>(2 * v.cb + 1), data.end(),
                  std::byte{0});
      }
      const auto back = f.get(chained ? "/chain" : "/contig");
      REQUIRE(back);
      CHECK(*back == data);
    }
  }
}

TEST_CASE("exfat: repair refuses a contiguous file when no length says where it ends") {
  damaged v;
  set_lengths(v, v.contig, ~std::uint64_t{0}, ~std::uint64_t{0});
  CHECK(v.check().size_mismatches >= 1);
  exfat::repair_report fixed;
  const auto r = repair_in_place(v, fixed);
  REQUIRE(!r);
  CHECK(r.error() == exfat::error::corrupt);
  CHECK_EQ(fixed.sets_removed, 0u);
  CHECK_EQ(fixed.clusters_freed, 0u);
}

namespace {
// Makes `e` a contiguous file of `size` bytes, all written, at `first`.
void claim(damaged& v, const exfat::entry_info& e, std::uint32_t first, std::uint64_t size) {
  store_le32(v.drive.media.data() + entry_offset(e, 1) + 20, first);
  v.drive.media[entry_offset(e, 1) + 1] = std::byte{3}; // NoFatChain
  set_lengths(v, e, size, size);
}
std::vector<std::byte> chain_data(const damaged& v) {
  auto data = pattern(2, v.cb);
  const auto rest = pattern(4, 2 * v.cb);
  data.insert(data.end(), rest.begin(), rest.end());
  return data;
}
// The fixture's files, but for the damaged one, `but`.
void expect_files(damaged& v, std::string_view but) {
  disk copy(v.drive.media);
  fs f(copy);
  REQUIRE(f.mount({.read_only = true}));
  if (but != "/contig")
    CHECK(same(f.get("/contig"), pattern(1, 3 * v.cb)));
  if (but != "/chain")
    CHECK(same(f.get("/chain"), chain_data(v)));
  if (but != "/spacer")
    CHECK(same(f.get("/spacer"), pattern(3, v.cb)));
  CHECK(same(f.get("/dir/inner"), text("i")));
}
exfat::entry_info stat(damaged& v, std::string_view path) {
  disk copy(v.drive.media);
  fs f(copy);
  REQUIRE(f.mount({.read_only = true}));
  auto e = f.stat(path);
  REQUIRE(e);
  return *e;
}
// Repairs a file whose length runs into others: it is cut to its own `clusters`, and nothing
// else is lost.
void expect_cut(damaged& v, const char* path, std::uint32_t clusters,
                std::span<const std::byte> data) {
  CHECK(v.check().cross_links >= 1);
  exfat::repair_report fixed;
  REQUIRE(repair_in_place(v, fixed));
  CHECK_EQ(fixed.sets_removed, 0u);
  CHECK_EQ(fixed.sets_rewritten, 1u);
  CHECK_EQ(fixed.chains_cut, 0u);
  CHECK_EQ(fixed.undecided, 0u);
  expect_clean(v.check());
  expect_files(v, path);
  CHECK_EQ(stat(v, path).size, std::uint64_t{clusters} * v.cb);
  disk copy(v.drive.media);
  fs f(copy);
  REQUIRE(f.mount({.read_only = true}));
  CHECK(same(f.get(path), data));
}
} // namespace

// The clusters, in order: /contig's three, /chain's first, /spacer's, /chain's other two,
// /dir's and /dir/inner's, then free ones.
TEST_CASE("exfat: repair cuts a file whose length runs into other files, and keeps them") {
  { // the valid data length is right: what lies past it is given up
    damaged v;
    set_lengths(v, v.contig, 8 * v.cb, 3 * v.cb);
    expect_cut(v, "/contig", 3, pattern(1, 3 * v.cb));
  }
  { // both lengths are wrong, and reach clusters the bitmap calls free
    damaged v;
    set_lengths(v, v.contig, 20 * v.cb, 20 * v.cb);
    expect_cut(v, "/contig", 3, pattern(1, 3 * v.cb));
  }
  { // the same, found after the files it runs into
    damaged v;
    const auto spacer = stat(v, "/spacer");
    set_lengths(v, spacer, 20 * v.cb, 20 * v.cb);
    expect_cut(v, "/spacer", 1, pattern(3, v.cb));
  }
}

namespace {
// A directory whose first file runs into the twelve after it, more than the checker remembers
// a first cluster of, and into the directory after those, which holds a file.
void crowd(damaged& v) {
  {
    disk copy(v.drive.media);
    fs f(copy);
    REQUIRE(f.mount());
    REQUIRE(f.mkdir("/dir/many"));
    // Grown first, so that none of its own clusters lies among the files'.
    for (int i = 0; i < 16; ++i)
      REQUIRE(f.put("/dir/many/early " + std::to_string(i), text("e")));
    for (int i = 0; i < 16; ++i)
      REQUIRE(f.remove("/dir/many/early " + std::to_string(i)));
    REQUIRE(f.put("/dir/many/a wrong length", pattern(20, v.cb)));
    for (int i = 0; i < 12; ++i)
      REQUIRE(f.put("/dir/many/" + std::to_string(i), pattern(static_cast<unsigned>(i), v.cb)));
    REQUIRE(f.mkdir("/dir/many/sub"));
    REQUIRE(f.put("/dir/many/sub/leaf", text("leaf")));
    expect_clean(f.check());
    REQUIRE(f.unmount());
    v.drive.media = copy.media;
  }
  set_lengths(v, stat(v, "/dir/many/a wrong length"), 60 * v.cb, 60 * v.cb);
  CHECK(v.check().cross_links > 8);
}
} // namespace

TEST_CASE("exfat: repair cuts one file out of a directory full of others") {
  damaged v;
  crowd(v);
  exfat::repair_report fixed;
  REQUIRE(repair_in_place(v, fixed));
  CHECK_EQ(fixed.sets_removed, 0u);
  expect_clean(v.check());
  expect_files(v, "");
  disk copy(v.drive.media);
  fs f(copy);
  REQUIRE(f.mount({.read_only = true}));
  const auto cut = f.get("/dir/many/a wrong length");
  REQUIRE(cut);
  REQUIRE(cut->size() >= v.cb);
  const auto start = pattern(20, v.cb);
  CHECK(std::equal(start.begin(), start.end(), cut->begin()));
  for (int i = 0; i < 12; ++i)
    CHECK(same(f.get("/dir/many/" + std::to_string(i)), pattern(static_cast<unsigned>(i), v.cb)));
  CHECK(same(f.get("/dir/many/sub/leaf"), text("leaf")));
}

// The file in the last directory claims /spacer's cluster, and both look sound.
TEST_CASE("exfat: repair sees a collision inside a directory whose cluster another file claims") {
  damaged v;
  crowd(v);
  claim(v, stat(v, "/dir/many/sub/leaf"), stat(v, "/spacer").first_cluster, v.cb - 1);
  exfat::repair_report fixed;
  const auto r = repair_in_place(v, fixed);
  CHECK(!r);
  CHECK_EQ(fixed.undecided, 1u);
  CHECK(!fixed.changed());
}

TEST_CASE("exfat: a set that proves none of another file's clusters is the one deleted") {
  { // it starts inside /contig and runs into free clusters
    damaged v;
    claim(v, v.chain, v.contig.first_cluster + 1, 20 * v.cb);
    exfat::repair_report fixed;
    REQUIRE(repair_in_place(v, fixed));
    CHECK_EQ(fixed.sets_removed, 1u);
    expect_clean(v.check());
    expect_files(v, "/chain");
  }
  { // the same, found first
    damaged v;
    claim(v, v.contig, v.chain.first_cluster, 20 * v.cb);
    exfat::repair_report fixed;
    REQUIRE(repair_in_place(v, fixed));
    CHECK_EQ(fixed.sets_removed, 1u);
    expect_clean(v.check());
    expect_files(v, "/contig");
  }
  { // it claims the allocation bitmap, which keeps its cluster against a set that looks sound
    damaged v;
    claim(v, v.contig, 2, v.cb);
    exfat::repair_report fixed;
    REQUIRE(repair_in_place(v, fixed));
    CHECK_EQ(fixed.sets_removed, 1u);
    CHECK_EQ(fixed.undecided, 0u);
    expect_clean(v.check());
    expect_files(v, "/contig");
  }
}

// Both sets look sound (every cluster allocated, all of it written), or neither does: which
// one is damaged cannot be told, so nothing is deleted, freed or rewritten.
TEST_CASE("exfat: repair changes nothing when it cannot tell whose a cluster is") {
  for (const bool sound : {true, false}) {
    damaged v;
    set_lengths(v, v.contig, 5 * v.cb, 5 * v.cb); // /chain's first cluster and /spacer
    if (!sound) { // each claims a cluster of its own that the bitmap calls free
      v.set_bit(v.contig.first_cluster, false);
      v.set_bit(stat(v, "/spacer").first_cluster + 1, false); // /chain's second
    }
    const auto before = v.drive.media;
    disk copy(v.drive.media);
    {
      fs f(copy);
      REQUIRE(f.mount());
      CHECK(!f.vol.needs_repair());
      exfat::repair_report fixed;
      const auto r = f.repair(&fixed);
      REQUIRE(!r);
      CHECK(r.error() == exfat::error::corrupt);
      CHECK_EQ(fixed.undecided, sound ? 2u : 1u);
      CHECK(!fixed.changed());
      // It is known to be damaged now: no writes, and the next mount finds it dirty.
      CHECK(f.vol.needs_repair());
      CHECK(f.mkdir("/new").error() == exfat::error::needs_repair);
      REQUIRE(f.unmount());
    }
    const std::ptrdiff_t boot = 24 * 512; // both boot regions: VolumeDirty is set there
    CHECK(std::equal(before.begin() + boot, before.end(), copy.media.begin() + boot));
    fs f(copy);
    REQUIRE(f.mount());
    CHECK(f.vol.was_dirty());
  }
}

// Two directories at one cluster are one that grew only when they have one name in one place.
// /spacer comes before /dir in the root, so a repair that took them for one deleted /dir, and
// with it the files past /spacer's length.
TEST_CASE("exfat: repair deletes no directory for a shorter one damaged to start where it does") {
  damaged v;
  {
    fs f(v.drive);
    REQUIRE(f.mount());
    for (char c = 'a'; c < 'a' + 8; ++c)
      REQUIRE(f.put(std::string("/dir/") + c, text("in the second cluster too")));
    REQUIRE(f.unmount());
  }
  const auto dir = stat(v, "/dir"), spacer = stat(v, "/spacer");
  REQUIRE(dir.size == 2 * v.cb);
  store_le16(v.drive.media.data() + entry_offset(spacer) + 4, exfat::attr::directory);
  claim(v, spacer, dir.first_cluster, v.cb);
  exfat::repair_report fixed;
  const auto r = repair_in_place(v, fixed);
  REQUIRE(!r);
  CHECK(r.error() == exfat::error::corrupt);
  CHECK(fixed.undecided >= 1);
  CHECK(!fixed.changed());
  disk copy(v.drive.media);
  fs f(copy);
  REQUIRE(f.mount({.read_only = true}));
  CHECK_EQ(f.list("/dir").size(), 9u);
}

TEST_CASE("exfat: repair ends a chain that loops and a directory that holds itself") {
  { // /chain's third cluster points back at its second: the length holds, the end does not
    damaged v;
    const std::size_t fat = static_cast<std::size_t>(v.geo.fat_offset) * 512;
    const auto next = [&](std::uint32_t c) { return v.drive.media.data() + fat + 4 * c; };
    const std::uint32_t second = load_le32(next(v.chain.first_cluster));
    store_le32(next(load_le32(next(second))), second);
    set_lengths(v, v.chain, 9 * v.cb, 9 * v.cb);
    CHECK_EQ(v.check().cross_links, 1u);
    exfat::repair_report fixed;
    REQUIRE(repair_in_place(v, fixed));
    CHECK_EQ(fixed.sets_removed, 0u);
    CHECK_EQ(fixed.chains_cut, 1u);
    expect_clean(v.check());
    expect_files(v, ""); // the three clusters there are, whole
  }
  { // /dir/inner becomes a directory at /dir's own cluster
    damaged v;
    const auto inner = stat(v, "/dir/inner");
    store_le16(v.drive.media.data() + entry_offset(inner) + 4, exfat::attr::directory);
    claim(v, inner, stat(v, "/dir").first_cluster, v.cb);
    CHECK_EQ(v.check().cross_links, 1u);
    exfat::repair_report fixed;
    REQUIRE(repair_in_place(v, fixed));
    CHECK_EQ(fixed.sets_removed, 1u);
    expect_clean(v.check());
    CHECK(stat(v, "/dir").is_dir());
  }
}

TEST_CASE("exfat: an empty file with a first cluster loses the cluster, not its name") {
  damaged v;
  set_lengths(v, v.contig, 0, 0);
  CHECK_EQ(v.check().size_mismatches, 1u);
  exfat::repair_report fixed;
  REQUIRE(repair_in_place(v, fixed));
  CHECK_EQ(fixed.sets_removed, 0u);
  CHECK_EQ(fixed.clusters_freed, 3u);
  expect_clean(v.check());
  const auto e = stat(v, "/contig");
  CHECK_EQ(e.first_cluster, 0u);
  CHECK(!e.contiguous);
}

TEST_CASE("exfat: repair asks for the bitmap words it needs") {
  damaged v;
  disk copy(v.drive.media);
  fs f(copy);
  REQUIRE(f.mount());
  std::vector<std::uint64_t> bits(exfat::repair_bitmap_words(f.vol.geometry()) - 1);
  const auto r = wait(copy.dev, exfat::repair(f.vol, std::span(bits)));
  CHECK(!r && r.error() == exfat::error::invalid_argument);
  CHECK(!f.vol.needs_repair()); // it did not begin
}

// Volumes our repair calls whole, as fsck.exfat sees them.
TEST_CASE("exfat: fsck.exfat finds a volume we repaired clean") {
  const std::string fsck = tool("fsck.exfat");
  if (fsck.empty())
    SKIP("fsck.exfat (exfatprogs) is not installed");
  struct damage {
    const char* what;
    void (*make)(damaged&);
  };
  const damage kinds[] = {
      {"none", [](damaged&) {}},
      {"chain past the volume",
       [](damaged& v) { set_lengths(v, v.chain, ~std::uint64_t{0}, ~std::uint64_t{0}); }},
      {"contiguous past the volume",
       [](damaged& v) { set_lengths(v, v.contig, ~std::uint64_t{0}, 2 * v.cb + 1); }},
      {"runs into others, valid length right",
       [](damaged& v) { set_lengths(v, v.contig, 8 * v.cb, 3 * v.cb); }},
      {"runs into others, both lengths wrong",
       [](damaged& v) { set_lengths(v, v.contig, 20 * v.cb, 20 * v.cb); }},
      {"starts inside another",
       [](damaged& v) { claim(v, v.chain, v.contig.first_cluster + 1, 20 * v.cb); }},
      {"two names", [](damaged& v) { claim(v, v.chain, v.contig.first_cluster, 3 * v.cb); }},
      {"empty with a cluster", [](damaged& v) { set_lengths(v, v.contig, 0, 0); }},
  };
  for (const damage& kind : kinds) {
    damaged v;
    kind.make(v);
    temp_file img;
    img.store(v.drive.media);
    const bool whole = v.check().clean();
    if ((sh(fsck + " -n " + img.path) == 0) != whole) {
      std::fprintf(stderr, "%s, before the repair: %s\n", kind.what,
                   capture(fsck + " -n " + img.path).c_str());
      CHECK(false); // the two disagree on what is damage
    }
    exfat::repair_report fixed;
    REQUIRE(repair_in_place(v, fixed));
    img.store(v.drive.media);
    const std::string out = capture(fsck + " -n " + img.path);
    const bool clean = sh(fsck + " -n " + img.path) == 0 && out.find("clean") != std::string::npos;
    CHECK(clean);
    if (!clean)
      std::fprintf(stderr, "%s, repaired: %s\n", kind.what, out.c_str());
  }
}

namespace {
// Writes `types` as entries after /dir/inner's set (in its directory's one sector), byte 1
// of each its SecondaryCount (for a label, its CharacterCount); returns their offset.
std::size_t put_after_inner(damaged& v, std::initializer_list<std::pair<int, int>> types) {
  disk copy(v.drive.media);
  fs f(copy);
  REQUIRE(f.mount({.read_only = true}));
  const auto inner = f.stat("/dir/inner");
  REQUIRE(inner);
  const std::size_t at = entry_offset(*inner, inner->slot_count - 1) + 32;
  std::size_t k = 0;
  for (const auto& [type, count] : types) {
    v.drive.media[at + 32 * k] = std::byte{static_cast<std::uint8_t>(type)};
    v.drive.media[at + 32 * k++ + 1] = std::byte{static_cast<std::uint8_t>(count)};
  }
  return at;
}
// Repairs a copy of v and returns its entry bytes at [at, at + 32 n).
std::vector<std::byte> repaired_entries(damaged& v, std::size_t at, std::size_t n) {
  disk copy(v.drive.media);
  {
    fs f(copy);
    REQUIRE(f.mount());
    REQUIRE(f.repair());
    REQUIRE(f.unmount());
  }
  return {copy.media.begin() + static_cast<std::ptrdiff_t>(at),
          copy.media.begin() + static_cast<std::ptrdiff_t>(at + 32 * n)};
}
} // namespace

// exFAT 6.3.2 and 8.2: a benign primary (here 0xBE, unknown) and its SecondaryCount
// secondaries are one set, which an implementation keeps unmodified; a secondary past
// that count, or after a critical primary other than a file (the label has no
// SecondaryCount, 7.3), is in no set. check() and repair() agree on which is which.
TEST_CASE("exfat: a benign primary's secondaries are its set, others outside a set orphans") {
  { // the shape the fuzzer found: 0xBE with four secondaries of both importances
    damaged v;
    const std::size_t at =
        put_after_inner(v, {{0xbe, 4}, {0xcd, 4}, {0xde, 4}, {0xee, 4}, {0xfe, 4}});
    expect_clean(v.check());
    const auto kept = repaired_entries(v, at, 5);
    CHECK(std::equal(kept.begin(), kept.end(),
                     v.drive.media.begin() + static_cast<std::ptrdiff_t>(at)));
  }
  { // one secondary past a TexFAT padding entry's count (7.10: an unrecognized benign
    // primary): an orphan, deleted alone
    damaged v;
    const std::size_t at = put_after_inner(v, {{0xa1, 1}, {0xe0, 0}, {0xe1, 0}});
    CHECK_EQ(v.check().orphan_entries, 1u);
    exfat::repair_report fixed;
    expect_clean(v.repaired(&fixed));
    CHECK_EQ(fixed.broken_removed, 1u);
    const auto after = repaired_entries(v, at, 3);
    CHECK_EQ(std::to_integer<int>(after[32]), 0xe0); // the benign primary's secondary kept
    CHECK_EQ(std::to_integer<int>(after[64]), 0x61); // the orphan's in-use bit cleared
  }
  { // a secondary after the root's label, whose byte 1 is a character count, not a
    // SecondaryCount (the bitmap entry moved to the root's free entry to make room)
    damaged v;
    auto& m = v.drive.media;
    const std::size_t label = v.root_slot(0), next = v.root_slot(1), last = v.root_slot(15);
    REQUIRE(std::to_integer<int>(m[label]) == exfat::entry_type::label);
    REQUIRE(std::to_integer<int>(m[next]) == exfat::entry_type::bitmap);
    REQUIRE(std::to_integer<int>(m[last]) == exfat::entry_type::end);
    std::memcpy(&m[last], &m[next], 32);
    std::memset(&m[next], 0, 32);
    m[next] = std::byte{exfat::entry_type::name};
    m[label + 1] = std::byte{1};
    store_le16(&m[label + 2], u'X');
    CHECK_EQ(v.check().orphan_entries, 1u);
    expect_clean(v.repaired());
    CHECK_EQ(std::to_integer<int>(repaired_entries(v, next, 1)[0]), 0x41);
  }
  { // an unused entry ends a benign primary's set: a secondary after it is an orphan
    damaged v;
    put_after_inner(v, {{0xbe, 2}, {0x05, 0}, {0xc1, 0}});
    CHECK_EQ(v.check().orphan_entries, 1u);
    expect_clean(v.repaired());
  }
}

// exFAT 8.2: an unrecognized critical primary entry in the root renders the volume
// invalid. The mount refuses it (unsupported), so repair never runs on it: deleting an
// entry whose meaning this library does not know could lose what a newer one keeps there.
// A benign primary there (a volume GUID) mounts.
TEST_CASE("exfat: an unknown critical primary in the root makes the volume refuse to mount") {
  for (const int type : {0x80, 0x84, 0x9f}) {
    damaged v;
    const std::size_t last = v.root_slot(15);
    REQUIRE(std::to_integer<int>(v.drive.media[last]) == exfat::entry_type::end);
    v.drive.media[last] = std::byte{static_cast<std::uint8_t>(type)};
    disk copy(v.drive.media);
    fs f(copy);
    const auto m = f.mount({.read_only = true});
    CHECK(!m && m.error() == exfat::error::unsupported);
  }
  damaged v;
  v.drive.media[v.root_slot(15)] = std::byte{exfat::entry_type::guid};
  expect_clean(v.check());
}

// exFAT 8.2: a critical primary entry other than a file in a directory other than the root
// renders that directory invalid. check() counts the directory; repair() deletes the entry
// (its secondaries, now outside any set, as orphans), and the directory's files keep.
TEST_CASE("exfat: a critical primary other than a file makes a subdirectory invalid") {
  { // a label in /dir
    damaged v;
    const std::size_t at = put_after_inner(v, {{exfat::entry_type::label, 0}});
    const auto r = v.check();
    CHECK_EQ(r.invalid_directories, 1u);
    CHECK_EQ(r.orphan_entries, 0u);
    exfat::repair_report fixed;
    const auto after = v.repaired(&fixed);
    expect_clean(after);
    CHECK_EQ(after.files, 4u); // /dir/inner among them
    CHECK_EQ(fixed.broken_removed, 1u);
    CHECK_EQ(std::to_integer<int>(repaired_entries(v, at, 1)[0]), 0x03);
  }
  { // two unknown critical primaries, the first with a secondary: one invalid directory
    damaged v;
    put_after_inner(v, {{0x84, 1}, {0xc1, 0}, {0x9f, 0}});
    const auto r = v.check();
    CHECK_EQ(r.invalid_directories, 1u);
    CHECK_EQ(r.orphan_entries, 1u);
    exfat::repair_report fixed;
    expect_clean(v.repaired(&fixed));
    CHECK_EQ(fixed.broken_removed, 3u);
  }
  { // type 80h, which without its in-use bit would end the directory before what follows
    damaged v;
    const std::size_t at = put_after_inner(v, {{0x80, 0}, {0xa1, 0}});
    expect_clean(v.repaired());
    CHECK_EQ(std::to_integer<int>(repaired_entries(v, at, 1)[0]), 0x01);
  }
}

// A system cluster (here the root's) whose bitmap bit is clear would go to the
// next allocation, and mkdir zeroes what it takes. The writable mount asks for repair.
TEST_CASE("exfat: a system cluster the bitmap calls free needs repair before writes") {
  damaged v;
  v.set_bit(v.geo.root_cluster, false);
  disk d(v.drive.media); // a fresh device: the edit is what it reads
  {                      // a mount that is not followed by a repair writes nothing
    fs f(d);
    REQUIRE(f.mount());
    REQUIRE(f.unmount());
    CHECK(d.media == v.drive.media);
  }
  {
    fs f(d);
    REQUIRE(f.mount());
    CHECK(!f.vol.was_dirty());
    CHECK(f.vol.needs_repair());
    CHECK(f.mkdir("/new").error() == exfat::error::needs_repair);
    CHECK_EQ(d.dev.stats().writes, 0u);
    exfat::repair_report fixed;
    REQUIRE(f.repair(&fixed));
    CHECK_EQ(fixed.bits_set, 1u);
    REQUIRE(f.mkdir("/new"));
    REQUIRE(f.unmount());
  }
  fs f(d);
  REQUIRE(f.mount());
  CHECK(!f.vol.needs_repair());
  expect_clean(f.check());
  CHECK(same(f.get("/contig"), pattern(1, 3 * v.cb)));
}

// An entry may claim a length up to 2^64 - 1; a read past 2^(32 + cluster shift) must not
// wrap its cluster index to a low one and return the file's first bytes.
TEST_CASE("exfat: a read past 2^32 clusters is corrupt, not a wrapped cluster") {
  damaged v;
  const std::uint64_t huge = std::uint64_t{1} << 42;
  store_le64(v.drive.media.data() + entry_offset(v.chain, 1) + 8, huge);
  store_le64(v.drive.media.data() + entry_offset(v.chain, 1) + 24, huge);
  v.reseal(v.chain);
  disk d(v.drive.media);
  fs f(d);
  REQUIRE(f.mount({.read_only = true}));
  auto h = f.open("/chain", {.write = false});
  REQUIRE(h);
  const std::uint64_t wrap = std::uint64_t{1} << (32 + v.geo.cluster_shift);
  CHECK_EQ(h->size, huge);
  const auto r = f.read(*h, wrap, 10);
  CHECK(!r && r.error() == exfat::error::corrupt);
}

// Else a program that reads to the end gets zeros for days.
TEST_CASE("exfat: a file longer than the volume is corrupt behind its valid data") {
  const std::uint64_t room = std::uint64_t{damaged{}.geo.cluster_count} * damaged{}.cb;
  for (const std::uint64_t size : {room, room + 1, std::uint64_t{1} << 62}) {
    damaged v;
    const std::uint64_t valid = v.cb;
    store_le64(v.drive.media.data() + entry_offset(v.chain, 1) + 8, valid);
    store_le64(v.drive.media.data() + entry_offset(v.chain, 1) + 24, size);
    v.reseal(v.chain);
    disk d(v.drive.media);
    fs f(d);
    REQUIRE(f.mount({.read_only = true}));
    auto h = f.open("/chain", {.write = false});
    REQUIRE(h);
    CHECK(f.read(*h, 0, 10).has_value());
    const auto behind = f.read(*h, valid, 10);
    CHECK_EQ(behind.has_value(), size == room);
    CHECK(behind.has_value() || behind.error() == exfat::error::corrupt);
  }
}

TEST_CASE("exfat: reading a corrupt volume ends with corrupt, never a hang") {
  damaged v;
  // The chain's second link points back at its first: a loop.
  const std::size_t fat = static_cast<std::size_t>(v.geo.fat_offset) * 512;
  const std::uint32_t c0 = v.chain.first_cluster;
  const std::uint32_t c1 = load_le32(v.drive.media.data() + fat + 4 * std::size_t{c0});
  store_le32(v.drive.media.data() + fat + 4 * std::size_t{c1}, c0);
  disk copy(v.drive.media);
  fs f(copy);
  REQUIRE(f.mount());
  const auto got = f.get("/chain"); // reads three clusters along a two-cluster loop
  CHECK(got.has_value());           // bounded by the size: the loop is read, not followed forever
  const auto r = f.check();
  CHECK(r.cross_links >= 1);
  // A contiguous file running off the end of the volume.
  store_le32(v.drive.media.data() + entry_offset(v.contig, 1) + 20, v.geo.cluster_count);
  v.reseal(v.contig);
  disk off(v.drive.media);
  fs g(off);
  REQUIRE(g.mount());
  auto c = g.get("/contig");
  REQUIRE(!c);
  CHECK(c.error() == exfat::error::corrupt);
  CHECK(g.check().bad_chains >= 1);
}
