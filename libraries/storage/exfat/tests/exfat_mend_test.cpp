// exfat: entry sets whose checksum alone is wrong, as a torn sector leaves them: what a lookup
// says, which clusters repair() brings each back with, which it deletes, and what the notes
// say. Also what a set says of its file otherwise: the read-only mark, and the times.
// exfat_torn_test.cpp has the sweeps of torn writes.
#include "harness.hpp"

#include <vtr/core/endian.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

using namespace vtr;
using namespace vtr::exfat::testing;

namespace {

constexpr std::size_t cb = 512; // tiny_clusters()

// The fields of a stream entry that an update writes (7.6).
enum field : std::size_t { valid_length = 32 + 8, first_cluster = 32 + 20, data_length = 32 + 24 };

// A volume, unmounted, whose media the cases damage. In cluster order: /run (3 clusters),
// /chain (its first), /spacer, /chain (two more, with a FAT chain), /dir, /dir/in, /dir/sub,
// /dir/sub/deep, /end (2).
struct sets {
  sets() : drive(small_blocks, false) {
    REQUIRE(format(drive, tiny_clusters()));
    fs f(drive);
    REQUIRE(f.mount());
    REQUIRE(f.put("/run", run));
    REQUIRE(f.put("/chain", std::span(chain).first(cb)));
    REQUIRE(f.put("/spacer", spacer));
    auto c = f.open("/chain");
    REQUIRE(c);
    REQUIRE(f.write(*c, cb, std::span(chain).subspan(cb)));
    REQUIRE(f.mkdir("/dir"));
    REQUIRE(f.put("/dir/in", in));
    REQUIRE(f.mkdir("/dir/sub"));
    REQUIRE(f.put("/dir/sub/deep", deep));
    REQUIRE(f.put("/end", end));
    REQUIRE(!f.stat("/chain")->contiguous);
    REQUIRE(f.stat("/run")->contiguous);
    expect_clean(f.check());
    geo = f.vol.geometry();
    REQUIRE(f.unmount());
  }
  exfat::entry_info at(const char* path) { return at(path, drive.media); }
  static exfat::entry_info at(const char* path, const std::vector<std::byte>& media) {
    disk d(media, false);
    fs f(d);
    REQUIRE(f.mount({.read_only = true}));
    const auto e = f.stat(path);
    REQUIRE(e);
    return *e;
  }
  std::byte* bytes(const exfat::entry_info& e, std::size_t offset) {
    return drive.media.data() + entry_offset(e, offset / 32) + offset % 32;
  }
  // Both lengths, with the checksum left as it is.
  void lengths(const exfat::entry_info& e, std::uint64_t n) {
    store_le64(bytes(e, valid_length), n);
    store_le64(bytes(e, data_length), n);
  }
  void allocate(std::uint32_t cluster) {
    drive.media[static_cast<std::size_t>(geo.cluster_sector(2)) * 512 + (cluster - 2) / 8] |=
        static_cast<std::byte>(1u << ((cluster - 2) % 8));
  }
  std::byte* fat(std::uint32_t cluster) {
    return drive.media.data() + static_cast<std::size_t>(geo.fat_offset) * 512 +
           4 * std::size_t{cluster};
  }
  std::vector<std::byte> run = pattern(1, 2 * cb + 100), chain = pattern(2, 3 * cb),
                         spacer = pattern(3, cb), in = pattern(4, 200), deep = pattern(5, 300),
                         end = pattern(6, 2 * cb);
  exfat::layout geo;
  disk drive;
};

// A volume repaired, then mounted again: what the repair made durable, and what it said.
struct mended {
  explicit mended(const std::vector<std::byte>& image, std::size_t room = 8)
      : notes(room), drive(repaired(image)), files(drive) {
    REQUIRE(files.mount());
    expect_clean(files.check());
  }
  std::vector<std::byte> repaired(const std::vector<std::byte>& image) {
    disk d(image, false);
    fs f(d);
    REQUIRE(f.mount());
    const auto r = f.repair(&fixed, notes);
    REQUIRE(r);
    found = *r;
    REQUIRE(f.unmount());
    return d.media;
  }
  bool begins(const char* path, std::span<const std::byte> want, std::size_t size) {
    const auto got = files.get(path);
    return got && got->size() == size && std::equal(want.begin(), want.end(), got->begin());
  }
  exfat::repair_report fixed;
  exfat::check_report found;
  std::vector<exfat::repair_note> notes;
  disk drive;
  fs<> files;
};

} // namespace

TEST_CASE("exfat: a lookup tells a damaged entry set from no file") {
  sets v;
  v.lengths(v.at("/run"), 44);
  disk d(v.drive.media, false);
  fs f(d);
  REQUIRE(f.mount({.read_only = true}));
  CHECK(f.stat("/run").error() == exfat::error::corrupt);
  CHECK(f.open("/RUN").error() == exfat::error::corrupt);
  CHECK(f.stat("/run/x").error() == exfat::error::corrupt);
  CHECK(f.stat("/rum").error() == exfat::error::not_found);
  CHECK(f.stat("/run2").error() == exfat::error::not_found);
  CHECK(same(f.get("/end"), v.end)); // a sound set behind it
  CHECK_EQ(f.check().bad_sets, 1u);
}

// On a volume that was unmounted, so that writes do not wait for a repair.
TEST_CASE("exfat: nothing is removed, made or renamed at a damaged set's name") {
  sets v;
  v.lengths(v.at("/run"), 44);
  disk d(v.drive.media, false);
  fs f(d);
  REQUIRE(f.mount());
  CHECK(f.remove("/run").error() == exfat::error::corrupt);
  CHECK(f.create("/run").error() == exfat::error::corrupt);
  CHECK(f.mkdir("/run").error() == exfat::error::corrupt);
  CHECK(f.rename("/run", "/ran").error() == exfat::error::corrupt);
  CHECK(f.rename("/end", "/run").error() == exfat::error::corrupt);
  CHECK(same(f.get("/end"), v.end));
  exfat::repair_report fixed;
  REQUIRE(f.repair(&fixed));
  CHECK_EQ(fixed.recovered, 1u);
}

TEST_CASE("exfat: a listing counts the damaged sets that it passes over") {
  for (const bool last : {false, true}) {
    sets v;
    v.lengths(v.at(last ? "/end" : "/run"), 44);
    v.lengths(v.at("/spacer"), 44);
    disk d(v.drive.media, false);
    fs f(d);
    REQUIRE(f.mount({.read_only = true}));
    auto place = f.vol.list(f.vol.root());
    int listed = 0;
    while (wait(d.dev, f.vol.next(place)))
      ++listed;
    CHECK_EQ(listed, 3);
    CHECK_EQ(place.damaged, 2u);
  }
}

TEST_CASE("exfat: a directory that holds only a damaged set is not removed as empty") {
  sets v;
  v.lengths(v.at("/dir/sub/deep"), 44);
  disk d(v.drive.media, false);
  fs f(d);
  REQUIRE(f.mount());
  CHECK(f.remove("/dir/sub").error() == exfat::error::not_empty);
  REQUIRE(f.repair());
  REQUIRE(f.remove("/dir/sub/deep"));
  CHECK(f.remove("/dir/sub"));
}

// A directory's set that is moved (its directory grew) stands twice for a moment, and the
// copy may be the torn one: the sound one is found, whichever comes first.
TEST_CASE("exfat: a lookup finds the sound set of a name behind a damaged one") {
  sets v;
  const auto first = v.at("/run"), second = v.at("/spacer");
  for (std::size_t k = 0; k < 3; ++k) // both now say /spacer
    std::memcpy(v.bytes(first, 32 * k), v.bytes(second, 32 * k), 32);
  *v.bytes(first, 2) ^= std::byte{1};
  disk d(v.drive.media, false);
  fs f(d);
  REQUIRE(f.mount({.read_only = true}));
  CHECK(same(f.get("/spacer"), v.spacer));
}

TEST_CASE("exfat: repair brings a set back with the clusters behind its first") {
  for (const std::uint64_t length : {std::uint64_t{2 * cb + 101}, std::uint64_t{3 * cb + 1},
                                     std::uint64_t{1} << 40, ~std::uint64_t{0}}) {
    sets v;
    v.lengths(v.at("/run"), length);
    v.lengths(v.at("/chain"), length);
    const std::size_t given = length < 3 * cb ? length : 3 * cb; // up to /chain's first cluster
    mended m(v.drive.media);
    CHECK(m.begins("/run", v.run, given));
    CHECK(m.begins("/chain", std::span(v.chain).first(given), given));
    CHECK(same(m.files.get("/spacer"), v.spacer));
    CHECK_EQ(m.found.bad_sets, 2u);
    CHECK_EQ(m.fixed.recovered, 2u);
    CHECK_EQ(m.fixed.sets_rewritten, 2u);
    CHECK_EQ(m.fixed.broken_removed, 0u);
    CHECK_EQ(m.fixed.clusters_freed, 0u);
    CHECK_EQ(m.fixed.chains_cut, 0u);
    REQUIRE(m.fixed.notes == 2);
    const auto entry = v.at("/spacer"); // any sound one: the root is one cluster or more
    CHECK(entry.slot_count == 3);
    CHECK_EQ(m.notes[0].name_view(), "run");
    CHECK_EQ(m.notes[0].size_before, length);
    CHECK_EQ(m.notes[0].size_after, given);
    CHECK(!m.notes[0].removed);
    CHECK_EQ(m.notes[1].name_view(), "chain");
    CHECK_EQ(entry_offset(m.files.stat("/run").value()),
             m.notes[0].entry.lba * 512 + m.notes[0].entry.offset);
  }
}

TEST_CASE("exfat: a note tells the larger length found") {
  for (const std::size_t larger : {std::size_t{valid_length}, std::size_t{data_length}}) {
    sets v;
    const auto e = v.at("/run");
    v.lengths(e, 44);
    store_le64(v.bytes(e, larger), 45);
    mended m(v.drive.media);
    REQUIRE(m.fixed.notes == 1);
    CHECK_EQ(m.notes[0].size_before, 45u);
    CHECK_EQ(m.notes[0].size_after, 45u);
  }
}

// Clusters that nothing has follow the file's, as after a cut that lost another's set.
TEST_CASE("exfat: a recovered file without a chain has no more clusters than its length needs") {
  sets v;
  const auto e = v.at("/end");
  for (const std::uint32_t behind : {2u, 3u, 5u})
    v.allocate(e.first_cluster + behind);
  const auto recovered = [&](std::uint64_t length, std::size_t size, std::uint32_t freed) {
    v.lengths(e, length);
    mended m(v.drive.media);
    CHECK(m.begins("/end", std::span(v.end).first(size < 2 * cb ? size : 2 * cb), size));
    CHECK_EQ(m.fixed.clusters_freed, freed);
  };
  recovered(cb, cb, 4);
  recovered(cb + 1, cb + 1, 3);
  recovered(2 * cb, 2 * cb, 3);
  recovered(2 * cb + 10, 2 * cb + 10, 2); // the length is a mix: old bytes of the cluster behind
  recovered(9 * cb, 4 * cb, 1);           // up to a free cluster
}

TEST_CASE("exfat: a recovered file with a chain keeps clusters that its length does not need") {
  sets v;
  v.lengths(v.at("/chain"), 44);
  mended m(v.drive.media);
  CHECK(m.begins("/chain", v.chain, 3 * cb));
  CHECK_EQ(m.fixed.clusters_freed, 0u);
}

TEST_CASE("exfat: a torn set of length 0 is an empty file, whatever its first cluster says") {
  sets v;
  const auto chain = v.at("/chain");
  v.lengths(v.at("/run"), 0);
  v.lengths(chain, 0);
  store_le32(v.bytes(chain, first_cluster), v.at("/spacer").first_cluster);
  mended m(v.drive.media);
  CHECK(m.begins("/run", {}, 0));
  CHECK(m.begins("/chain", {}, 0));
  CHECK(same(m.files.get("/spacer"), v.spacer));
  CHECK_EQ(m.fixed.recovered, 2u);
  CHECK_EQ(m.fixed.clusters_freed, 6u);
}

TEST_CASE("exfat: a recovered file's chain ends before a cluster it cannot have") {
  for (const int next : {0, 1, 2, 3}) { // another file's, a free one, none, itself
    sets v;
    const auto e = v.at("/chain");
    const std::uint32_t second = load_le32(v.fat(e.first_cluster));
    const std::array to{v.at("/spacer").first_cluster, v.at("/end").first_cluster + 9,
                        std::uint32_t{0xfffffff0}, e.first_cluster};
    v.lengths(e, 1);
    store_le32(v.fat(second), to[static_cast<std::size_t>(next)]);
    mended m(v.drive.media);
    CHECK(m.begins("/chain", std::span(v.chain).first(2 * cb), 2 * cb));
    CHECK(same(m.files.get("/spacer"), v.spacer));
    CHECK_EQ(m.fixed.chains_cut, 1u);
    CHECK_EQ(m.fixed.clusters_freed, 1u);
  }
}

// What a mixed first cluster can name: nothing of it is the file's, and the set is deleted.
TEST_CASE("exfat: a torn set whose first cluster is not its own is deleted, and named") {
  for (const int name : {0, 1, 2, 3}) {
    sets v;
    const auto e = v.at("/end");
    const std::array to{v.at("/spacer").first_cluster, // another file's
                        v.at("/run").first_cluster + 1, e.first_cluster + 9 /* free */,
                        std::uint32_t{0xfffffff0}};
    store_le32(v.bytes(e, first_cluster), to[static_cast<std::size_t>(name)]);
    mended m(v.drive.media);
    CHECK(m.files.stat("/end").error() == exfat::error::not_found);
    CHECK(same(m.files.get("/spacer"), v.spacer));
    CHECK(same(m.files.get("/run"), v.run));
    CHECK_EQ(m.fixed.recovered, 0u);
    CHECK_EQ(m.fixed.broken_removed, 1u);
    CHECK_EQ(m.fixed.clusters_freed, 2u);
    REQUIRE(m.fixed.notes == 1);
    CHECK_EQ(m.notes[0].name_view(), "end");
    CHECK(m.notes[0].removed);
    CHECK_EQ(m.notes[0].size_after, 0u);
  }
}

TEST_CASE("exfat: a torn set takes no cluster that two sound sets claimed") {
  sets v;
  const auto run = v.at("/run"), spacer = v.at("/spacer");
  // /run, sealed, is too long: through /chain's first cluster into /spacer. It is cut.
  store_le64(v.bytes(run, data_length), 5 * cb);
  std::array<std::byte, 96> set{};
  std::memcpy(set.data(), v.bytes(run, 0), set.size());
  store_le16(v.bytes(run, 2), exfat::set_checksum(set));
  store_le32(v.bytes(v.at("/end"), first_cluster), spacer.first_cluster);
  mended m(v.drive.media);
  CHECK(same(m.files.get("/spacer"), v.spacer));
  CHECK(same(m.files.get("/chain"), v.chain));
  CHECK(m.files.stat("/end").error() == exfat::error::not_found);
  CHECK_EQ(m.fixed.recovered, 0u);
}

TEST_CASE("exfat: a torn set without a first cluster is an empty file") {
  sets v;
  store_le32(v.bytes(v.at("/end"), first_cluster), 0);
  mended m(v.drive.media);
  CHECK(m.begins("/end", {}, 0));
  CHECK_EQ(m.fixed.recovered, 1u);
  CHECK_EQ(m.fixed.clusters_freed, 2u);
  CHECK(!m.notes[0].removed);
}

TEST_CASE("exfat: of two torn sets with one first cluster, the first has it") {
  sets v;
  const auto run = v.at("/run"), other = v.at("/end");
  v.lengths(run, 3 * cb);
  store_le32(v.bytes(other, first_cluster), run.first_cluster);
  mended m(v.drive.media, 1); // room for one note of the two
  CHECK(m.begins("/run", v.run, 3 * cb));
  CHECK(m.files.stat("/end").error() == exfat::error::not_found);
  CHECK_EQ(m.fixed.notes, 2u);
  CHECK_EQ(m.notes[0].name_view(), "run");
}

TEST_CASE("exfat: a set with a wrong checksum and a wrong name or hash is deleted") {
  for (const std::size_t offset : {std::size_t{32 + 4}, std::size_t{64 + 2}, std::size_t{32 + 3}}) {
    sets v;
    *v.bytes(v.at("/run"), offset) ^= std::byte{1};
    mended m(v.drive.media);
    CHECK_EQ(m.fixed.recovered, 0u);
    CHECK_EQ(m.fixed.notes, 0u);
    CHECK_EQ(m.fixed.broken_removed, 1u);
    CHECK_EQ(m.fixed.clusters_freed, 3u);
  }
}

// The sets in a torn directory are unseen until it is back, a torn one among them too; a file
// must not take the clusters that they turn out to have.
TEST_CASE("exfat: repair brings a torn directory back, with everything below it") {
  for (const std::uint64_t length : {std::uint64_t{0}, std::uint64_t{1} << 40}) {
    sets v;
    const auto dir = v.at("/dir"), sub = v.at("/dir/sub"), deep = v.at("/dir/sub/deep"),
               run = v.at("/run");
    v.lengths(dir, length);
    v.lengths(sub, length);
    v.lengths(deep, 301);
    v.lengths(run, 9 * cb);
    mended m(v.drive.media);
    CHECK(same(m.files.get("/dir/in"), v.in));
    CHECK(m.begins("/dir/sub/deep", v.deep, 301));
    CHECK(m.begins("/run", v.run, 3 * cb));
    CHECK(same(m.files.get("/end"), v.end));
    CHECK_EQ(m.found.bad_sets, 2u); // as check() counts them: the others were out of its sight
    CHECK_EQ(m.found.files, 3u);
    CHECK_EQ(m.fixed.recovered, 4u);
    CHECK_EQ(m.fixed.broken_removed, 0u);
    CHECK_EQ(m.fixed.clusters_freed, 0u);
    REQUIRE(m.fixed.notes == 4);
    CHECK_EQ(m.notes[0].name_view(), "dir");
    CHECK_EQ(m.notes[0].size_after, cb); // up to the cluster of /dir/in
    CHECK_EQ(m.notes[1].name_view(), "sub");
    CHECK_EQ(m.files.stat("/dir").value().size, cb);
  }
}

// The clusters behind a directory can be those of a file in it, whose set nothing has read yet.
TEST_CASE("exfat: a torn directory without a chain ends where its entries do") {
  constexpr int in_one = 5; // sets of three entries in a cluster of sixteen
  for (const int files : {1, in_one, 2 * in_one}) {
    for (const bool full : {false, true}) { // the last entry of its last cluster is used too
      disk d(small_blocks, false);
      REQUIRE(format(d, tiny_clusters()));
      fs f(d);
      REQUIRE(f.mount());
      REQUIRE(f.mkdir("/d"));
      for (int i = 0; i < files; ++i)
        REQUIRE(f.create("/d/" + std::to_string(i)));
      auto data = f.open("/d/0");
      REQUIRE(data);
      REQUIRE(f.write(*data, 0, pattern(9, 600))); // right behind /d
      const auto dir = f.stat("/d").value();
      const std::size_t clusters = files > in_one ? 2 : 1;
      REQUIRE(dir.contiguous);
      REQUIRE(dir.size == clusters * cb);
      REQUIRE(f.stat("/d/0")->first_cluster == dir.first_cluster + clusters);
      const auto at =
          static_cast<std::size_t>(f.vol.geometry().cluster_sector(dir.first_cluster)) * 512;
      REQUIRE(f.unmount());
      if (full && files % in_one == 0)
        d.media[at + clusters * cb - 32] = std::byte{0x05}; // a deleted file's
      for (const std::size_t length : {8u, 24u})            // the valid one and the data's
        store_le64(d.media.data() + entry_offset(dir, 1) + length, dir.size - 1);
      mended m(d.media);
      CHECK_EQ(m.files.stat("/d").value().size, clusters * cb);
      CHECK_EQ(m.files.list("/d").size(), static_cast<std::size_t>(files));
      CHECK(same(m.files.get("/d/0"), pattern(9, 600)));
      CHECK_EQ(m.fixed.recovered, 1u);
      CHECK_EQ(m.fixed.broken_removed, 0u);
      CHECK_EQ(m.notes[0].size_after, clusters * cb);
    }
  }
}

TEST_CASE("exfat: a torn directory without a usable first cluster is deleted") {
  for (const std::uint32_t first : {0u, 0xfffffff0u}) {
    sets v;
    store_le32(v.bytes(v.at("/dir/sub"), first_cluster), first);
    mended m(v.drive.media);
    CHECK(m.files.stat("/dir/sub").error() == exfat::error::not_found);
    CHECK(same(m.files.get("/dir/in"), v.in));
    CHECK_EQ(m.fixed.clusters_freed, 2u); // its own, and the file's in it
    REQUIRE(m.fixed.notes == 1);
    CHECK(m.notes[0].removed);
  }
}

TEST_CASE("exfat: open_existing opens what is there, for reading or for writing") {
  sets v;
  const auto e = v.at("/run");
  *v.bytes(e, 4) |= std::byte{exfat::attr::read_only};
  std::array<std::byte, 96> set{};
  std::memcpy(set.data(), v.bytes(e, 0), set.size());
  store_le16(v.bytes(e, 2), exfat::set_checksum(set));
  disk d(v.drive.media, false);
  fs f(d);
  REQUIRE(f.mount());
  REQUIRE(f.put("/a.txt", text("old")));
  const auto open = [&](std::string_view path, bool write) {
    return wait(d.dev, f.vol.open_existing(path, write));
  };
  auto reading = open("/a.txt", false);
  REQUIRE(reading);
  CHECK(same(f.read(*reading, 0, 16), text("old")));
  CHECK(f.write(*reading, 0, text("new")).error() == exfat::error::read_only);
  auto writing = open("/a.txt", true);
  REQUIRE(writing);
  CHECK(f.write(*writing, 0, text("new")));
  CHECK(same(f.get("/a.txt"), text("new")));
  auto kept = open("/run", true);
  REQUIRE(kept);
  CHECK(f.write(*kept, 0, text("new")).error() == exfat::error::read_only);
  CHECK(open("/missing", true).error() == exfat::error::not_found);
  CHECK(f.stat("/missing").error() == exfat::error::not_found);
  for (const std::string_view path : {"/", "/dir"}) {
    const auto dir = open(path, false);
    REQUIRE(dir);
    CHECK(dir->is_dir());
  }
  REQUIRE(f.unmount());
}

TEST_CASE("exfat: a file marked read-only is not written, cut or emptied") {
  sets v;
  const auto e = v.at("/run");
  *v.bytes(e, 4) |= std::byte{exfat::attr::read_only};
  std::array<std::byte, 96> set{};
  std::memcpy(set.data(), v.bytes(e, 0), set.size());
  store_le16(v.bytes(e, 2), exfat::set_checksum(set));
  disk d(v.drive.media, false);
  fs f(d);
  REQUIRE(f.mount());
  auto opened = f.open("/run");
  REQUIRE(opened);
  auto listed = f.vol.handle(f.stat("/run").value());
  for (exfat::file* h : {&*opened, &listed}) {
    CHECK(f.write(*h, 0, text("x")).error() == exfat::error::read_only);
    CHECK(f.truncate(*h, 5).error() == exfat::error::read_only);
  }
  CHECK(f.open("/run", {.create = true, .truncate = true}).error() == exfat::error::read_only);
  CHECK(same(f.get("/run"), v.run));
  REQUIRE(f.rename("/run", "/ran")); // the mark is about the contents
  auto renamed = f.open("/ran");
  REQUIRE(renamed);
  CHECK(f.truncate(*renamed, 5).error() == exfat::error::read_only);
  REQUIRE(f.remove("/ran"));
  REQUIRE(f.unmount());
}

TEST_CASE("exfat: the time set before a mount stays, and one that exFAT cannot write is refused") {
  disk d(small_blocks, false);
  REQUIRE(format(d, tiny_clusters()));
  fs f(d);
  REQUIRE(f.vol.set_time(
      {.year = 2026, .month = 12, .day = 24, .hour = 23, .minute = 59, .second = 58}));
  REQUIRE(f.mount());
  const auto stamp = [&](const char* path) {
    REQUIRE(f.create(path));
    return f.stat(path).value().modify_time;
  };
  const std::uint32_t want = 46u << 25 | 12u << 21 | 24u << 16 | 23u << 11 | 59u << 5 | 29u;
  CHECK_EQ(stamp("/a"), want);
  for (const exfat::calendar_time& bad :
       std::initializer_list<exfat::calendar_time>{{.year = 1979},
                                                   {.year = 2108},
                                                   {.year = 1970},
                                                   {.month = 0},
                                                   {.month = 13},
                                                   {.day = 0},
                                                   {.day = 32},
                                                   {.hour = 24},
                                                   {.minute = 60},
                                                   {.second = 60}})
    CHECK(!f.vol.set_time(bad));
  CHECK_EQ(stamp("/b"), want);
  CHECK(f.vol.set_time({.year = 2107, .month = 12, .day = 31}));
  CHECK(f.vol.set_time({.year = 1980}));
  REQUIRE(f.unmount());
  REQUIRE(f.mount({.time = exfat::timestamp(1981, 2, 3)})); // the option still wins
  CHECK_EQ(stamp("/c"), 1u << 25 | 2u << 21 | 3u << 16);
  REQUIRE(f.unmount());
}
