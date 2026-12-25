// fat: a directory's limit of 65536 entries, met by a chain that is a loop and by one that is full.
#include "harness.hpp"

#include <vtr/core/endian.hpp>

#include <cstdint>

using namespace vtr;
using namespace vtr::fat::testing;

namespace {

constexpr std::uint32_t a_cluster = 512 / 32; // entries of one
constexpr std::uint32_t most_clusters = fat::max_dir_entries / a_cluster;

// A FAT32 volume whose root is this many clusters long, and has every entry taken by one that no
// name is found in.
struct full_root {
  explicit full_root(std::uint32_t clusters) : drive(fat32_blocks, false) {
    shape = *format(drive, fat32_options());
    REQUIRE(shape.cluster_count > 2 * most_clusters);
    for (std::uint32_t i = 0; i < clusters; ++i) {
      link(i, i + 1 == clusters ? 0x0fffffff : shape.root_cluster + i + 1);
      for (std::uint32_t k = 0; k < a_cluster; ++k) {
        entry(i, k)[0] = std::byte{'X'};
        entry(i, k)[11] = std::byte{fat::attr::volume_id};
      }
    }
  }
  // Of the `i`-th cluster of the root.
  std::byte* entry(std::uint32_t i, std::uint32_t k) {
    return drive.media.data() + shape.cluster_sector(shape.root_cluster + i) * 512 + k * 32uz;
  }
  void link(std::uint32_t i, std::uint32_t to) {
    for (std::uint32_t copy = 0; copy < shape.num_fats; ++copy)
      store_le32(drive.media.data() +
                     (std::size_t{shape.reserved} + copy * shape.fat_sectors) * 512 +
                     (shape.root_cluster + i) * 4uz,
                 to);
  }
  disk drive;
  fat::layout shape;
};

} // namespace

TEST_CASE("fat: a directory whose chain is a loop is read once up to a directory's limit") {
  full_root v(40);
  v.link(39, v.shape.root_cluster);
  fs f(v.drive);
  REQUIRE(f.mount({.read_only = true}));
  const auto before = v.drive.dev.stats().reads;
  const auto found = f.stat("/nothing");
  REQUIRE(!found);
  CHECK(found.error() == fat::error::corrupt);
  const auto reads = v.drive.dev.stats().reads - before;
  CHECK(reads >= most_clusters); // it was the limit that ended it
  CHECK(reads < most_clusters + most_clusters / 8);
}

TEST_CASE("fat: a directory takes 65536 entries, and one more is no_space") {
  full_root v(most_clusters);
  v.entry(most_clusters - 1, a_cluster - 1)[0] = std::byte{0xe5}; // its last one is free
  {
    fs f(v.drive);
    REQUIRE(f.mount());
    REQUIRE(f.put("/LAST", pattern(1, 9)));
    const auto more = f.open("/MORE", {.create = true});
    REQUIRE(!more);
    CHECK(more.error() == fat::error::no_space);
    CHECK(same(f.get("/LAST"), pattern(1, 9)));
    REQUIRE(f.unmount());
  }
  fs f(v.drive);
  REQUIRE(f.mount());
  CHECK(!f.vol.needs_repair());
  CHECK(same(f.get("/LAST"), pattern(1, 9)));
}
