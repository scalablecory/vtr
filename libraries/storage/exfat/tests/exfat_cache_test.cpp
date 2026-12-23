// exfat's sector cache when all of it is dirty: an operation that needs several sectors at once
// gets them, with the usual cache and with the smallest. Its own test so that exfat_test stays
// below the size limit.
#include "harness.hpp"

#include <string>
#include <vector>

using namespace vtr;
using namespace vtr::exfat::testing;

namespace {

// A write that fills the cache with file data, to a file whose name has 255 characters: its
// entry set takes 19 entries, 608 bytes, and its update needs them all in the cache.
// `before`: files with a set of three entries that come first in the directory.
template <class V>
void write_to_a_long_name(int before, std::size_t sectors) {
  disk d(small_blocks, false);
  REQUIRE(format(d));
  const std::string path = "/" + std::string(255, 'n');
  const auto bytes = pattern(3, 2 * cache_sectors * 512);
  auto want = std::vector<std::byte>(100);
  want.insert(want.end(), bytes.begin(), bytes.end());
  {
    fs f(d);
    REQUIRE(f.mount());
    for (int i = 0; i < before; ++i)
      REQUIRE(f.create("/" + std::to_string(i)));
    REQUIRE(f.create(path));
    REQUIRE(f.unmount());
  }
  {
    fs<V> f(d);
    REQUIRE(f.mount());
    auto h = f.open(path);
    REQUIRE(h);
    std::size_t spans = 1;
    for (std::size_t i = 1; i < h->slot_count; ++i)
      spans += h->slots[i].lba != h->slots[i - 1].lba;
    REQUIRE(spans == sectors);
    // Not at a sector boundary, so that every sector goes through the cache.
    const auto wrote = f.write(*h, 100, bytes);
    REQUIRE(wrote);
    CHECK_EQ(*wrote, bytes.size());
    REQUIRE(f.unmount());
  }
  fs f(d);
  REQUIRE(f.mount());
  CHECK(same(f.get(path), want));
  expect_clean(f.check());
}

} // namespace

TEST_CASE("exfat: a set of two sectors is updated when all the cache is dirty") {
  write_to_a_long_name<vol_t>(0, 2);
  write_to_a_long_name<small_vol>(0, 2);
}

// The most any step needs: the root's three own entries and four files' come before the set,
// whose first entry is then the last of a sector.
TEST_CASE("exfat: a set of three sectors is updated when all the cache is dirty") {
  write_to_a_long_name<vol_t>(4, 3);
  write_to_a_long_name<small_vol>(4, 3);
}
