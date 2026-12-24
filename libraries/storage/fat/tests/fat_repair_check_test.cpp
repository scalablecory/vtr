// fat_repair_fuzz's oracle (`fuzz/repair_damage.hpp`) on damage made by hand: which files it
// takes as untouched on each FAT type, and that it sees one that is gone, cut or changed.
#include "../fuzz/repair_damage.hpp"
#include <vtr/testing/testing.hpp>

#include <array>

using namespace vtr;
using namespace vtr::fat::fuzzing;
using fat::fat_type;

namespace {

constexpr std::array types{fat_type::fat12, fat_type::fat16, fat_type::fat32};
using paths = std::vector<std::string>;

const kept_file& named(const sample& s, std::string_view path) {
  const auto at = std::ranges::find(s.files, path, &kept_file::path);
  REQUIRE(at != s.files.end());
  return *at;
}
// The paths of the files that are touched when the damaged volume is `image`.
paths touched_in(const sample& s, const image_bytes& image) {
  paths out;
  for (const kept_file& file : s.files)
    if (block::testing::touched(file, s.image, image))
      out.push_back(file.path);
  return out;
}
// What the oracle misses on the volume `after`, which a repair made of `before`.
const kept_file* lost(const sample& s, const image_bytes& before, const image_bytes& after) {
  image_bytes disk(s.disk_bytes);
  std::ranges::copy(after, disk.begin());
  const auto on = std::make_unique<mounted>(disk);
  REQUIRE(on->mount({.read_only = true}));
  return block::testing::lost_file(s.files, s.image, before, list_files(*on, s, before));
}
std::size_t data_of(const sample& s, const kept_file& file) {
  return s.geo.cluster_sector(static_cast<std::uint32_t>(file.claim.first)) * 512;
}

} // namespace

TEST_CASE("fat repair check: the sample has its files and chains on each type, and is sound") {
  for (const fat_type type : types) {
    const sample s = make_sample(type);
    CHECK(s.geo.type == type);
    CHECK_EQ(s.files.size(), 19u);
    for (const char* const path : {"/even", "/dir/odd"}) { // four clusters, none beside another
      const kept_file& file = named(s, path);
      CHECK_EQ(file.bytes.size(), 2048u);
      const auto first = static_cast<std::uint32_t>(file.claim.first);
      CHECK(s.next(first) != first + 1);
    }
    image_bytes image = s.image, disk(s.disk_bytes);
    CHECK(lost_by_repair(s, image, disk) == nullptr);
    CHECK(lost(s, s.image, s.image) == nullptr);
  }
}

TEST_CASE("fat repair check: a file is touched through its entry, chain and directories") {
  for (const fat_type type : types) {
    const sample s = make_sample(type);
    const auto flipped = [&](std::size_t at, std::byte bits) {
      image_bytes image = s.image;
      image[at] ^= bits;
      return touched_in(s, image);
    };
    const kept_file &even = named(s, "/even"), &odd = named(s, "/dir/odd");
    CHECK(flipped(even.entry + 26, std::byte{1}) == paths{"/even"});
    CHECK(flipped(named(s, "/A longer name than one entry holds").entry - 31, std::byte{1}) ==
          paths{"/A longer name than one entry holds"});   // a character of its long name
    CHECK(flipped(data_of(s, odd), std::byte{1}).empty()); // data is not the damage's to touch
    // A link: its own file only, FAT12's shared bytes included; the other copy, nobody.
    const std::size_t other = std::size_t{s.geo.reserved} * 512 +
                              std::size_t{s.geo.num_fats - 1u} * s.geo.fat_sectors * 512;
    for (std::uint32_t c = static_cast<std::uint32_t>(odd.claim.first); s.geo.valid_cluster(c);
         c = s.next(c)) {
      image_bytes image = s.image;
      s.link(image, s.fat, c, 0);
      CHECK(touched_in(s, image) == paths{"/dir/odd"});
      image = s.image;
      s.link(image, other, c, 0);
      CHECK(touched_in(s, image).empty());
    }
  }
}

TEST_CASE("fat repair check: a directory's damage and an end mark touch the files behind them") {
  for (const fat_type type : types) {
    const sample s = make_sample(type);
    const kept_file &odd = named(s, "/dir/odd"), &last = named(s, "/dir/deeper/last");
    const std::size_t dir = odd.entry / 512 * 512;
    REQUIRE(s.image[dir] == std::byte{'.'});
    image_bytes image = s.image;
    image[dir + 26] ^= std::byte{1}; // "." of /dir
    CHECK(touched_in(s, image) == (paths{odd.path, last.path}));
    image = s.image;
    image[odd.entry] = std::byte{0}; // the end mark: "deeper" comes after it
    CHECK(touched_in(s, image) == (paths{odd.path, last.path}));
    image[odd.entry] = std::byte{0xe5}; // a deleted entry hides nothing
    CHECK(touched_in(s, image) == paths{odd.path});
  }
}

TEST_CASE("fat repair check: a file gone, cut or changed is lost") {
  for (const fat_type type : types) {
    const sample s = make_sample(type);
    const kept_file& first = named(s, "/FIRST");
    image_bytes image = s.image;
    image[first.entry] = std::byte{0xe5};
    CHECK(lost(s, s.image, image) == &first);
    image = s.image;
    image[data_of(s, first) + 99] ^= std::byte{1};
    CHECK(lost(s, s.image, image) == &first);
    image = s.image;
    store_le32(&image[first.entry + 28], 99);
    CHECK(lost(s, s.image, image) == &first);
  }
}

TEST_CASE("fat repair check: a file under another's entry counts when that made its claim") {
  for (const fat_type type : types) {
    const sample s = make_sample(type);
    const kept_file &first = named(s, "/FIRST"), &other = named(s, "/none");
    image_bytes damaged = s.image;
    std::memcpy(&damaged[other.entry + 20], &damaged[first.entry + 20], 2);
    std::memcpy(&damaged[other.entry + 26], &damaged[first.entry + 26], 6);
    image_bytes repaired = damaged;
    repaired[first.entry] = std::byte{0xe5};
    CHECK(lost(s, damaged, repaired) == nullptr);
    store_le32(&damaged[other.entry + 28], 101); // another size: not the same file
    CHECK(lost(s, damaged, repaired) == &first);
  }
}
