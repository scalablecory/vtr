// free_bytes(): the free space, counted against the checker, with and without memory for whole
// requests, over a bitmap that ends inside a byte, and after requests that failed.
#include "harness.hpp"

#include <array>
#include <memory>
#include <vector>
#include <vtr/exfat/detail/bitmap.hpp>

using namespace vtr;
using namespace vtr::exfat::testing;

namespace {

// 4 sectors for whole requests, where a device may read to.
struct request_memory {
  alignas(4096) std::array<std::byte, 4 * 512> bytes;
};

template <class Fs>
exfat::result<std::uint64_t> free_bytes(Fs& f, std::span<std::byte> memory = {}) {
  return wait(f.drive.dev, f.vol.free_bytes(memory));
}
template <class Fs>
std::uint64_t checked(Fs& f) {
  return std::uint64_t{f.check().free_clusters} * f.vol.geometry().cluster_bytes;
}

} // namespace

TEST_CASE("exfat space: the free bytes are what the checker counts, whatever the bitmap's end") {
  const auto memory = std::make_unique<request_memory>();
  bool odd = false;
  // One cluster less each time: a bitmap that ends at each bit of a byte.
  for (std::size_t less = 0; less < 9; ++less) {
    disk d(mid_blocks - less);
    REQUIRE(format(d, tiny_clusters()));
    fs f(d);
    REQUIRE(f.mount());
    odd = odd || f.vol.geometry().cluster_count % 8 != 0;
    REQUIRE(f.put("/a", pattern(1, 30000))); // its bits are in the cache alone
    const auto whole = free_bytes(f, memory->bytes);
    const auto single = free_bytes(f);
    REQUIRE(whole);
    REQUIRE(single);
    CHECK_EQ(*whole, checked(f));
    CHECK_EQ(*single, checked(f));
    REQUIRE(f.remove("/a"));
    const auto after = free_bytes(f, memory->bytes);
    REQUIRE(after);
    CHECK_EQ(*after, *whole + 59 * 512); // 30,000 bytes
    REQUIRE(f.unmount());
  }
  CHECK(odd);
}

TEST_CASE("exfat space: a count into memory asks for many sectors at once, and changes nothing") {
  const auto memory = std::make_unique<request_memory>();
  disk d(64 * 1024);
  REQUIRE(format(d, tiny_clusters()));
  fs f(d);
  REQUIRE(f.mount());
  const std::uint32_t sectors = (f.vol.geometry().cluster_count + 4095) / 4096;
  CHECK(sectors > 12);
  const auto before = d.dev.stats();
  REQUIRE(free_bytes(f, memory->bytes));
  CHECK(d.dev.stats().reads - before.reads <= sectors / 4 + 2);
  CHECK_EQ(d.dev.stats().writes, before.writes);
}

TEST_CASE("exfat space: a count that fails says so and the next one is right") {
  disk d(64 * 1024);
  REQUIRE(format(d, tiny_clusters()));
  const auto memory = std::make_unique<request_memory>();
  for (const bool whole : {true, false}) {
    fs<small_vol> f(d);
    const auto into = whole ? std::span<std::byte>(memory->bytes) : std::span<std::byte>{};
    CHECK(free_bytes(f, into).error() == exfat::error::invalid_argument); // not mounted
    REQUIRE(f.mount());
    static long asked;
    asked = 0;
    before_request = [](device& on) { on.fail_next(++asked == 3 ? 1 : 0); };
    const auto failed = free_bytes(f, into);
    before_request = nullptr;
    d.dev.fail_next(0);
    REQUIRE(!failed);
    CHECK(failed.error() == exfat::error::io);
    const auto then = free_bytes(f, into);
    REQUIRE(then);
    CHECK_EQ(*then, checked(f));
    REQUIRE(f.unmount());
  }
}

TEST_CASE("exfat space: a bitmap's clear bits are counted up to any bit") {
  std::array<std::byte, 24> bits{};
  for (std::size_t i = 0; i < bits.size(); ++i)
    bits[i] = static_cast<std::byte>(i * 37 + 11);
  std::uint32_t clear = 0;
  for (std::uint32_t count = 0; count < 192; ++count) {
    CHECK_EQ(exfat::detail::clear_bits(bits, count), clear);
    clear += (std::to_integer<unsigned>(bits[count / 8]) >> (count % 8) & 1) == 0;
  }
  CHECK_EQ(exfat::detail::clear_bits(bits, 192), clear);
}
