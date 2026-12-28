// Where the simulated device is as unkind as a disk may be: a flush covers only the writes
// that had completed, a failed flush may have lost what it covered for good, and a power cut
// damages the write on its way also where there is no write cache.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

constexpr std::size_t blocks = 64, bytes_per_block = 512;

struct disk {
  explicit disk(block::memory_options o = {})
      : media(blocks * bytes_per_block), cache(o.volatile_cache ? media.size() : 0),
        log(media.size()), dev(o, media, cache, log) {}

  // A write of `count` blocks of `value`, begun and not yet completed.
  struct writing {
    std::vector<std::byte> bytes;
    std::optional<bool> worked;
  };
  void begin(writing& w, std::uint64_t lba, std::size_t count, std::uint8_t value,
             io::block_write how = io::block_write::none) {
    w.bytes.assign(count * bytes_per_block, std::byte{value});
    start_detached([](disk& d, writing& out, std::uint64_t at, io::block_write o) -> task<void> {
      lease data = lease::borrow(out.bytes);
      data.commit(static_cast<std::uint32_t>(out.bytes.size()));
      try {
        out.worked = (co_await d.dev.write_blocks(at, std::move(data), {}, o)).status.has_value();
      } catch (const failure&) {
        out.worked = false;
      }
    }(*this, w, lba, how));
  }
  void begin_flush(std::optional<bool>& worked) {
    start_detached([](disk& d, std::optional<bool>& out) -> task<void> {
      try {
        out = (co_await d.dev.flush()).has_value();
      } catch (const failure&) {
        out = false;
      }
    }(*this, worked));
  }
  bool write(std::uint64_t lba, std::size_t count, std::uint8_t value,
             io::block_write how = io::block_write::none) {
    writing w;
    begin(w, lba, count, value, how);
    while (!w.worked && dev.poll()) {
    }
    return w.worked.value_or(false);
  }
  bool flush() {
    std::optional<bool> worked;
    begin_flush(worked);
    while (!worked && dev.poll()) {
    }
    return worked.value_or(false);
  }
  bool can_read(std::uint64_t lba) {
    std::vector<std::byte> bytes(bytes_per_block);
    std::optional<bool> worked;
    start_detached(
        [](disk& d, std::uint64_t at, lease into, std::optional<bool>& out) -> task<void> {
          try {
            out = (co_await d.dev.read_blocks(at, 1, std::move(into))).status.has_value();
          } catch (const failure&) {
            out = false;
          }
        }(*this, lba, lease::borrow(bytes), worked));
    while (!worked && dev.poll()) {
    }
    return worked.value_or(false);
  }
  void cut(const block::power_faults& how = block::lose_every_unflushed_write) {
    dev.power_cut(how);
    dev.power_on();
  }
  // How many bytes of block `lba` are `value`, on the media or as a read sees them.
  [[nodiscard]] std::size_t held(std::uint64_t lba, std::uint8_t value) const {
    return count_in(dev.media(), lba, value);
  }
  [[nodiscard]] std::size_t seen(std::uint64_t lba, std::uint8_t value) const {
    return count_in(dev.visible(), lba, value);
  }
  static std::size_t count_in(std::span<const std::byte> image, std::uint64_t lba,
                              std::uint8_t value) {
    return static_cast<std::size_t>(std::ranges::count(
        image.subspan(static_cast<std::size_t>(lba) * bytes_per_block, bytes_per_block),
        std::byte{value}));
  }

  std::vector<std::byte> media, cache, log;
  block::memory_device<8, 16> dev;
};

} // namespace

TEST_CASE("block: a flush does not cover a write that is still in flight") {
  disk d;
  disk::writing late, later;
  std::optional<bool> flushed;
  REQUIRE(d.write(1, 2, 0x11));
  d.begin(late, 5, 1, 0x22);
  d.begin(later, 9, 3, 0x33);
  d.begin_flush(flushed);
  while (d.dev.poll()) {
  }
  CHECK(late.worked == true);
  CHECK(later.worked == true);
  CHECK(flushed == true);
  CHECK_EQ(d.dev.unflushed(), 2u);
  d.cut();
  CHECK_EQ(d.held(1, 0x11), bytes_per_block);
  CHECK_EQ(d.held(2, 0x11), bytes_per_block);
  CHECK_EQ(d.held(5, 0x22), 0u);
  CHECK_EQ(d.held(11, 0x33), 0u);

  // They keep their data past a flush that saves an older write, and the next one covers them.
  REQUIRE(d.write(20, 1, 0x66));
  d.begin(late, 5, 1, 0x44);
  d.begin(later, 9, 3, 0x55);
  REQUIRE(d.flush());
  REQUIRE(d.flush());
  d.cut();
  CHECK_EQ(d.held(5, 0x44), bytes_per_block);
  for (const std::uint64_t lba : {9u, 10u, 11u})
    CHECK_EQ(d.held(lba, 0x55), bytes_per_block);
}

TEST_CASE("block: what a failed flush covered may be lost, and flushing again does not help") {
  unsigned kept = 0, lost = 0;
  for (std::uint64_t seed = 1; seed <= 16; ++seed) {
    disk d({.seed = seed});
    REQUIRE(d.write(3, 1, 0x11));
    REQUIRE(d.write(4, 1, 0x11));
    d.dev.fail_next(1);
    CHECK(!d.flush());
    CHECK_EQ(d.dev.unflushed(), 0u);
    CHECK(d.flush()); // says that all is well
    for (const std::uint64_t lba : {3u, 4u}) {
      CHECK_EQ(d.seen(lba, 0x11), bytes_per_block); // and so do reads, until the power goes
      const std::size_t there = d.held(lba, 0x11);
      CHECK(there == 0 || there == bytes_per_block);
      ++(there == 0 ? lost : kept);
    }
    REQUIRE(d.write(3, 2, 0x11)); // only writing again helps
    REQUIRE(d.flush());
    d.cut();
    CHECK_EQ(d.held(3, 0x11), bytes_per_block);
    CHECK_EQ(d.held(4, 0x11), bytes_per_block);
  }
  CHECK(kept > 4);
  CHECK(lost > 4);

  disk kind({.failed_flush_loses = false});
  REQUIRE(kind.write(3, 1, 0x11));
  kind.dev.fail_next(1);
  CHECK(!kind.flush());
  CHECK_EQ(kind.dev.unflushed(), 1u);
  CHECK(kind.flush());
  CHECK_EQ(kind.held(3, 0x11), bytes_per_block);
}

TEST_CASE("block: a disk whose flush lies says yes, and a cut takes what it covered") {
  for (const auto how : {io::block_write::none, io::block_write::fua})
    for (const bool lies : {false, true}) {
      disk d({.flush_lies = lies});
      REQUIRE(d.write(3, 2, 0x11, how));
      if (how == io::block_write::none)
        CHECK(d.flush());
      CHECK_EQ(d.dev.unflushed(), lies ? 1u : 0u);
      CHECK_EQ(d.seen(3, 0x11), bytes_per_block);
      d.cut();
      CHECK_EQ(d.held(3, 0x11), lies ? 0u : bytes_per_block);
    }
}

TEST_CASE("block: a power cut damages the write on its way, also with no write cache or as FUA") {
  for (const bool cached : {false, true}) {
    const auto how = cached ? io::block_write::fua : io::block_write::none;
    unsigned whole = 0, absent = 0, torn = 0;
    for (std::uint64_t seed = 1; seed <= 64; ++seed) {
      disk d({.volatile_cache = cached});
      REQUIRE(d.write(7, 2, 0x11, how));
      d.dev.cut_power_after_writes(1, {.seed = seed});
      CHECK(!d.write(8, 1, 0x22, how));
      d.dev.power_on();
      CHECK_EQ(d.held(7, 0x11), bytes_per_block); // an earlier one is safe
      const std::size_t landed = d.held(8, 0x22);
      CHECK_EQ(landed + d.held(8, 0x11), bytes_per_block);
      ++(landed == 0 ? absent : landed == bytes_per_block ? whole : torn);
      REQUIRE(d.write(8, 1, 0x33, how)); // and the device goes on
      CHECK_EQ(d.held(8, 0x33), bytes_per_block);
      CHECK_EQ(d.dev.unflushed(), 0u);
    }
    CHECK(whole > 8);
    CHECK(absent > 8);
    CHECK(torn > 2); // one in nine: a third of the writes, a third of a torn one's blocks
  }
}

TEST_CASE("block: with torn_blocks_fail() a torn sector cannot be read until it is written") {
  // The blocks of one sector, all of which share a torn one's fate.
  for (const std::uint32_t sector : {1u, 8u}) {
    unsigned torn = 0;
    for (std::uint64_t seed = 1; seed <= 64; ++seed) {
      disk d;
      std::vector<block::block_health> health(blocks);
      d.dev.torn_blocks_fail(health, sector);
      REQUIRE(d.write(16, 8, 0x11));
      REQUIRE(d.flush());
      d.dev.cut_power_after_writes(1, {.seed = seed});
      CHECK(!d.write(18, 1, 0x22));
      d.dev.power_on();
      const std::size_t landed = d.held(18, 0x22);
      const bool is_torn = landed != 0 && landed != bytes_per_block;
      for (std::uint64_t lba = 0; lba < blocks; ++lba)
        CHECK_EQ(d.can_read(lba), !(is_torn && lba / sector == 18 / sector));
      if (!is_torn)
        continue;
      ++torn;
      // A write to a block of the sector cures that one; as long as only the cache has it, a
      // cut brings the failure back.
      const std::uint64_t cured = sector == 1 ? 18 : 17;
      REQUIRE(d.write(cured, 1, 0x33));
      CHECK(d.can_read(cured));
      CHECK_EQ(d.can_read(18), sector == 1);
      d.cut();
      CHECK(!d.can_read(cured));
      REQUIRE(d.write(cured, 1, 0x33));
      REQUIRE(d.flush());
      d.cut();
      CHECK(d.can_read(cured));
      CHECK_EQ(d.held(cured, 0x33), bytes_per_block);
    }
    CHECK(torn > 2);
  }
}

TEST_CASE("block: a write over one still in flight ends as the later one, on the media too") {
  for (const bool cached : {false, true}) {
    disk d({.volatile_cache = cached, .shuffle_completions = true});
    disk::writing first, second;
    d.begin(first, 12, 2, 0x11);
    d.begin(second, 13, 2, 0x22);
    while (d.dev.poll()) {
    }
    CHECK(first.worked == true);
    CHECK(second.worked == true);
    REQUIRE(d.flush());
    CHECK_EQ(d.held(12, 0x11), bytes_per_block);
    CHECK_EQ(d.held(13, 0x22), bytes_per_block);
    CHECK_EQ(d.seen(13, 0x22), bytes_per_block);
  }
}
