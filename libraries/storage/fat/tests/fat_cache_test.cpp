// fat's sector cache when all of it is dirty: an operation that needs several FAT sectors at
// once gets them, with the usual cache and with the smallest, and does not load them in turn
// for ever. Its own test so that fat_test stays below the size limit.
#include "harness.hpp"

#include <cstring>
#include <vector>

using namespace vtr;
using namespace vtr::fat::testing;

namespace {

// Makes the volume of `f` hold only dirty file data: single sectors written into `file`, which
// has them all. `want` is what the file holds, and follows.
template <class V>
void fill_with_dirty_data(fs<V>& f, fat::file& file, std::vector<std::byte>& want) {
  for (std::size_t i = 0; i < 2 * cache_sectors; ++i) {
    const auto text = pattern(static_cast<std::uint32_t>(10 + i), 512);
    REQUIRE(f.write(file, i * 512, text));
    std::memcpy(want.data() + i * 512, text.data(), text.size());
  }
}

// /first.bin of `first` clusters, /tail.bin of one and /after.bin of `after` follow one another
// from cluster 2 on, a sector each. Appends a cluster to /tail.bin when the cache is full of
// dirty data, and checks the volume.
template <class V>
void append_from_a_dirty_cache(std::size_t blocks, fat::fat_type type, std::size_t first,
                               std::size_t after) {
  disk d(blocks, false);
  REQUIRE(format(d, {.sectors_per_cluster = 1}));
  auto before = pattern(1, first * 512);
  const auto behind = pattern(2, after * 512), tail = pattern(3, 512);
  {
    fs f(d);
    REQUIRE(f.mount());
    REQUIRE(f.vol.geometry().type == type);
    REQUIRE(f.put("/first.bin", before));
    REQUIRE(f.put("/tail.bin", tail));
    REQUIRE(f.put("/after.bin", behind));
    REQUIRE(f.unmount());
  }
  fs<V> f(d);
  REQUIRE(f.mount());
  auto other = f.open("/first.bin"), last = f.open("/tail.bin");
  REQUIRE(other && last);
  CHECK_EQ(last->first_cluster, 2 + first);
  fill_with_dirty_data(f, *other, before);
  const auto reads = d.dev.stats().reads;
  const auto wrote = f.write(*last, 512, tail);
  REQUIRE(wrote);
  CHECK(d.dev.stats().reads - reads < 2 * f.vol.geometry().fat_sectors + 8);
  REQUIRE(f.unmount());
  fs again(d);
  REQUIRE(again.mount());
  auto twice = tail;
  twice.insert(twice.end(), tail.begin(), tail.end());
  CHECK(same(again.get("/tail.bin"), twice));
  CHECK(same(again.get("/first.bin"), before));
  CHECK(same(again.get("/after.bin"), behind));
  expect_clean(again.check());
}

} // namespace

// The FAT16 entries of the file's last cluster and of the first free one are in two sectors.
TEST_CASE("fat: an append that needs two FAT sectors ends when all the cache is dirty") {
  append_from_a_dirty_cache<vol_t>(fat16_blocks, fat::fat_type::fat16, 40, 300);
  append_from_a_dirty_cache<small_vol>(fat16_blocks, fat::fat_type::fat16, 40, 300);
}

// The slot taken for a miss is chosen before the sync that a dirty metadata one needs, and that
// sync loads FSInfo into the same slot.
TEST_CASE("fat: a miss in a cache of dirty FAT sectors writes the free count before it goes on") {
  constexpr std::size_t entries = 128; // of a FAT32 sector
  disk d(fat32_blocks, false);
  REQUIRE(format(d, fat32_options()));
  const auto first = pattern(1, (entries - 3) * 512), big = pattern(2, 4 * entries * 512);
  {
    fs f(d);
    REQUIRE(f.mount());
    REQUIRE(f.put("/first.bin", first));
    // The entries of FAT sectors 1 to 4, all of them. A name without long parts, which would
    // leave the directory's sector dirty when it is removed.
    REQUIRE(f.put("/BIG.BIN", big));
    REQUIRE(f.unmount());
  }
  const auto count_on_disk = [&] { return load_le32(d.media.data() + 512 + 488); };
  const std::uint32_t before = count_on_disk();
  {
    fs<small_vol> f(d);
    REQUIRE(f.mount());
    REQUIRE(f.remove("/BIG.BIN"));
    CHECK_EQ(f.vol.stats().metadata_evictions, 0u); // the four sectors wait in the cache
    CHECK_EQ(count_on_disk(), before);
    REQUIRE(f.stat("/first.bin"));                  // the root directory is not there
    CHECK_EQ(f.vol.stats().metadata_evictions, 2u); // for the directory, and for FSInfo
    CHECK_EQ(count_on_disk(), before + 4 * entries);
    REQUIRE(f.sync());
    REQUIRE(f.unmount());
  }
  fs again(d);
  REQUIRE(again.mount());
  CHECK_EQ(again.vol.free_hint(), before + 4 * entries);
  const auto report = again.check();
  expect_clean(report);
  CHECK_EQ(report.free_clusters, before + 4 * entries);
  CHECK(same(again.get("/first.bin"), first));
}

// The most any step needs: the FAT12 entry of cluster 341, the file's last, is in FAT sectors 0
// and 1, and that of cluster 1365, the first free one, in sectors 3 and 4.
TEST_CASE("fat: an append that needs four FAT sectors ends when all the cache is dirty") {
  append_from_a_dirty_cache<vol_t>(3000, fat::fat_type::fat12, 339, 1023);
  append_from_a_dirty_cache<small_vol>(3000, fat::fat_type::fat12, 339, 1023);
}
