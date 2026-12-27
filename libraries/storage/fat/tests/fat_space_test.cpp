// free_bytes(): the free space of each FAT type, counted against the checker, with and without
// memory for whole requests, and kept while the volume changes.
#include "harness.hpp"

#include <array>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace vtr;
using namespace vtr::fat::testing;

namespace {

struct disk_size {
  std::size_t blocks;
  fat::format_options how;
};
const disk_size every_type[] = {
    {fat12_blocks, {}}, {fat16_blocks, {}}, {fat32_blocks, fat32_options()}};

template <class Fs>
fat::result<std::uint64_t> free_bytes(Fs& f, std::span<std::byte> memory = {}) {
  return wait(f.drive.dev, f.vol.free_bytes(memory));
}
template <class Fs>
std::uint64_t checked(Fs& f) {
  return std::uint64_t{f.check().free_clusters} * f.vol.geometry().cluster_bytes;
}

// 16 sectors for whole requests, where a device may read to.
struct request_memory {
  alignas(4096) std::array<std::byte, 16 * 512> bytes;
};

} // namespace

TEST_CASE("fat space: the free bytes are what the checker counts, with sectors that wait to be "
          "written") {
  const auto memory = std::make_unique<request_memory>();
  for (const disk_size& size : every_type) {
    disk d(size.blocks);
    REQUIRE(format(d, size.how));
    fs f(d);
    REQUIRE(f.mount());
    REQUIRE(f.put("/a", pattern(1, 300000))); // its part of the FAT is in the cache alone
    std::vector<std::uint64_t> counts;
    for (const bool whole : {true, false}) {
      const auto open =
          free_bytes(f, whole ? std::span<std::byte>(memory->bytes) : std::span<std::byte>{});
      REQUIRE(open);
      counts.push_back(*open);
      REQUIRE(f.unmount());
      REQUIRE(f.mount());
      REQUIRE(f.put(whole ? "/b" : "/c", {})); // no cluster
    }
    CHECK_EQ(counts[0], checked(f));
    CHECK_EQ(counts[1], checked(f));
    REQUIRE(f.unmount());
  }
}

TEST_CASE("fat space: the count is kept while files come and go, and read again after a mount") {
  for (const disk_size& size : every_type) {
    disk d(size.blocks);
    REQUIRE(format(d, size.how));
    fs f(d);
    REQUIRE(f.mount());
    REQUIRE(free_bytes(f));
    REQUIRE(f.put("/a", pattern(1, 300000)));
    REQUIRE(f.mkdir("/d"));
    REQUIRE(f.put("/d/b", pattern(2, 70000)));
    REQUIRE(f.remove("/a"));
    const auto reads = d.dev.stats().reads;
    const auto kept = free_bytes(f);
    CHECK_EQ(d.dev.stats().reads, reads);
    REQUIRE(kept);
    CHECK_EQ(*kept, checked(f));
    REQUIRE(f.unmount());

    // Another system's change, which no count of ours knows: a free cluster that is in use now.
    const fat::layout shape = f.vol.geometry();
    std::byte* const table = d.media.data() + std::size_t{shape.reserved} * 512;
    if (shape.type != fat::fat_type::fat12) {
      const std::size_t entry = shape.type == fat::fat_type::fat16 ? 2 : 4;
      std::byte* const last = table + (shape.cluster_count + 1) * entry;
      std::memset(last, 0xff, entry);
      std::copy(d.media.begin(), d.media.end(), d.cache.begin());
      REQUIRE(f.mount({.read_only = true}));
      const auto less = free_bytes(f);
      REQUIRE(less);
      CHECK_EQ(*less, *kept - shape.cluster_bytes); // whatever FSInfo says
    }
  }
}

TEST_CASE("fat space: a count into memory asks for many sectors at once, and never past the FAT") {
  const auto memory = std::make_unique<request_memory>();
  disk d(fat32_blocks);
  REQUIRE(format(d, fat32_options()));
  fs f(d);
  REQUIRE(f.mount());
  const auto before = d.dev.stats();
  const auto many = free_bytes(f, memory->bytes);
  const auto requests = d.dev.stats().reads - before.reads;
  CHECK_EQ(d.dev.stats().writes, before.writes);
  REQUIRE(many);
  CHECK_EQ(*many, checked(f));
  const std::uint32_t sectors = f.vol.geometry().fat_sectors;
  CHECK(sectors > 600);
  CHECK(requests <= sectors / 16 + 3);
}

TEST_CASE("fat space: a count that fails says so and the next one is right") {
  disk d(fat32_blocks);
  REQUIRE(format(d, fat32_options()));
  const auto memory = std::make_unique<request_memory>();
  for (const bool whole : {true, false}) {
    fs f(d);
    const auto into = whole ? std::span<std::byte>(memory->bytes) : std::span<std::byte>{};
    CHECK(free_bytes(f, into).error() == fat::error::invalid_argument); // not mounted
    REQUIRE(f.mount());
    long asked = 0;
    static long* count;
    count = &asked;
    before_request = [](device& on) { on.fail_next(++*count == 5 ? 1 : 0); };
    const auto failed = free_bytes(f, into);
    before_request = nullptr;
    d.dev.fail_next(0);
    REQUIRE(!failed);
    CHECK(failed.error() == fat::error::io);
    const auto then = free_bytes(f, into);
    REQUIRE(then);
    CHECK_EQ(*then, checked(f));
    REQUIRE(f.unmount());
  }
}
