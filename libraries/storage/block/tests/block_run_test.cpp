// sector_run.hpp: how long a run may be for each limit of a device and each cached sector in its
// way, what a write past the cache leaves in it, and the one request in both directions.
#include <vtr/block/legacy.hpp>
#include <vtr/block/sector_run.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/testing/testing.hpp>

#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

using namespace vtr;

namespace {

enum class holds : std::uint8_t { data, table };
using entry = block::cached_sector<holds>;
using cache_t = std::array<entry, 5>;

constexpr entry clean(std::uint64_t lba) { return {.lba = lba, .valid = true}; }
constexpr entry dirty(std::uint64_t lba) { return {.lba = lba, .valid = true, .dirty = true}; }

alignas(64) std::array<std::byte, std::size_t{16} * 512> memory;

std::uint32_t reading(const cache_t& cache, std::uint64_t lba) {
  return block::run_sectors(std::span<const entry>(cache), {.max_sectors = 16},
                            block::direction::read, lba, memory);
}

using device = block::legacy::memory_device<>;

bool run(device& dev, task<bool> t) {
  std::optional<bool> out;
  struct starter {
    static task<void> store(task<bool> t, std::optional<bool>& out) { out = co_await std::move(t); }
  };
  start_detached(starter::store(std::move(t), out));
  for (int i = 0; i < 100 && !out; ++i)
    dev.poll();
  REQUIRE(out.has_value());
  return *out;
}

} // namespace

TEST_CASE("block: a run is as long as the buffer's whole sectors and the device's limit, from an "
          "address the device takes") {
  const cache_t cache{};
  const auto most = [&](std::span<const std::byte> buffer, block::transfer_limits limits) {
    return block::run_sectors(std::span<const entry>(cache), limits, block::direction::write, 100,
                              buffer);
  };
  const std::span<const std::byte> all(memory);
  CHECK_EQ(most(all, {.max_sectors = 16}), 16u);
  CHECK_EQ(most(all, {.max_sectors = 15}), 15u);
  CHECK_EQ(most(all, {.max_sectors = 1}), 1u);
  CHECK_EQ(most(all.first(3 * 512 - 1), {.max_sectors = 16}), 2u);
  CHECK_EQ(most(all.first(511), {.max_sectors = 16}), 0u);
  CHECK_EQ(most(all, {.sector_bytes = 4096, .max_sectors = 16}), 2u);
  CHECK_EQ(most(all.subspan(32), {.max_sectors = 16, .alignment = 64}), 0u);
  CHECK_EQ(most(all.subspan(64), {.max_sectors = 16, .alignment = 64}), 15u);
}

TEST_CASE("block: a read run stops before the first dirty sector, wherever its entry is") {
  CHECK_EQ(reading({clean(100), clean(105)}, 100), 16u);
  CHECK_EQ(reading({dirty(100)}, 100), 0u);
  CHECK_EQ(reading({dirty(115)}, 100), 15u);
  CHECK_EQ(reading({dirty(116)}, 100), 16u); // the first past it
  CHECK_EQ(reading({dirty(117)}, 100), 16u);
  CHECK_EQ(reading({dirty(99)}, 100), 16u); // the last before it
  CHECK_EQ(reading({dirty(110), clean(101), dirty(104)}, 100), 4u);
  CHECK_EQ(reading({dirty(104), clean(101), dirty(110)}, 100), 4u);
  entry unused = dirty(104);
  unused.valid = false;
  CHECK_EQ(reading({unused}, 100), 16u);
  // A write needs none of the old bytes: a dirty sector is no obstacle.
  const cache_t cache{dirty(104)};
  CHECK_EQ(block::run_sectors(std::span<const entry>(cache), {.max_sectors = 16},
                              block::direction::write, 100, memory),
           16u);
}

TEST_CASE("block: a write past the cache drops its sectors, but a dirty one only on success") {
  for (const bool written : {true, false}) {
    cache_t cache{clean(100), dirty(103), clean(104), dirty(99), clean(102)};
    block::run_written(std::span<entry>(cache), 100, 4, written);
    CHECK(!cache[0].valid);
    CHECK(!cache[4].valid);
    CHECK_EQ(cache[1].valid, !written);
    CHECK_EQ(cache[1].dirty, !written);
    CHECK(cache[2].valid); // the first past the run
    CHECK(cache[3].valid && cache[3].dirty);
  }
}

TEST_CASE("block: a transfer moves its sectors in one request, and says when the device failed") {
  std::vector<std::byte> media(std::size_t{64} * 512), cache(media.size()), log(8 * 512);
  device dev({}, media, cache, log);
  const std::span<std::byte> bytes = std::span<std::byte>(memory).first(std::size_t{4} * 512);
  std::memset(bytes.data(), 0x5a, bytes.size());
  const auto writes = dev.stats().writes, reads = dev.stats().reads;
  CHECK(run(dev, block::transfer(dev, block::direction::write, 8, 4, bytes)));
  CHECK_EQ(dev.stats().writes, writes + 1);
  std::memset(bytes.data(), 0, bytes.size());
  CHECK(run(dev, block::transfer(dev, block::direction::read, 8, 4, bytes)));
  CHECK_EQ(dev.stats().reads, reads + 1);
  std::vector<std::byte> expected(bytes.size(), std::byte{0x5a});
  CHECK(std::memcmp(bytes.data(), expected.data(), expected.size()) == 0);
  dev.fail_next(1);
  CHECK(!run(dev, block::transfer(dev, block::direction::read, 8, 4, bytes)));
  dev.fail_next(1);
  CHECK(!run(dev, block::transfer(dev, block::direction::write, 8, 4, bytes)));
}
