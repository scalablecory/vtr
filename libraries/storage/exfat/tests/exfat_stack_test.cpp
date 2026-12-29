// The stack does not grow with a file's length. A task that ends without having waited resumes its
// caller on top of itself where symmetric transfer is no tail call (GCC without optimization, and
// with a debug build's), so a loop that awaits one for each cluster nests as deep as the file is
// long. The device notes how deep the stack is at each request; a file ten times as long may not
// make it deeper. Mirrored in libraries/storage/fat/tests/fat_stack_test.cpp: change both.
#include "harness.hpp"

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace {
using namespace vtr;
using namespace vtr::exfat::testing;

struct sounding_device : device {
  using device::device;
  auto read_blocks(std::uint64_t lba, std::uint32_t count, lease into,
                   io::cancel_token stop = {}) noexcept {
    note();
    return device::read_blocks(lba, count, std::move(into), stop);
  }
  auto write_blocks(std::uint64_t lba, lease data, io::cancel_token stop = {},
                    io::block_write how = io::block_write::none) noexcept {
    note();
    return device::write_blocks(lba, std::move(data), stop, how);
  }
  auto flush(io::cancel_token stop = {}) noexcept {
    note();
    return device::flush(stop);
  }
  [[gnu::noinline]] void note() noexcept {
    lowest = std::min(lowest, reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0)));
  }
  std::uintptr_t lowest = ~std::uintptr_t{0};
};
using volume = exfat::volume<sounding_device, cache_sectors>;
using sounding_disk = disk_of<sounding_device>;

// `work`, and then a sync, so that the device is asked something before the stack is taken down.
task<exfat::result<void>> and_sync(task<exfat::result<void>> work, volume& on) {
  if (auto done = co_await std::move(work); !done)
    co_return done;
  co_return co_await on.sync();
}
task<exfat::result<void>> write(volume& on, exfat::file& to, std::uint64_t at, lease data) {
  auto wrote = co_await on.write(to, at, std::move(data));
  if (!wrote.first)
    co_return std::unexpected(wrote.first.error());
  co_return exfat::result<void>{};
}
task<exfat::result<void>> check_all(volume& on, std::span<std::uint64_t> bits, bool& clean) {
  const auto found = co_await exfat::check(on, bits);
  if (!found)
    co_return std::unexpected(found.error());
  clean = found->clean();
  co_return exfat::result<void>{};
}
task<exfat::result<void>> repair_all(volume& on, std::span<std::uint64_t> bits, bool& clean) {
  const auto found = co_await exfat::repair(on, bits);
  if (!found)
    co_return std::unexpected(found.error());
  clean = found->clean();
  co_return exfat::result<void>{};
}
task<exfat::result<void>> repair_lost(volume& on, std::span<std::uint64_t> bits,
                                      exfat::repair_report& what) {
  const auto found = co_await exfat::repair(on, bits, &what);
  if (!found)
    co_return std::unexpected(found.error());
  co_return exfat::result<void>{};
}

enum step : std::size_t {
  write_run,
  make_chain,
  grow_chain,
  check,
  repair,
  cut,
  remove,
  free,
  steps
};
constexpr const char* names[] = {
    "a write",  "a run that becomes a chain", "a longer chain", "check()", "repair()", "truncate()",
    "remove()", "a repair that frees"};

// The bytes of stack that each step took, with a file of `clusters` clusters.
std::array<std::uintptr_t, steps> depths(std::uint32_t clusters) {
  sounding_disk on(small_blocks, false);
  std::vector<std::byte> scratch(64 * 512);
  REQUIRE(wait(on.dev, exfat::format(on.dev, std::span(scratch), tiny_clusters())));
  fs<volume, sounding_disk> f(on);
  REQUIRE(f.mount());
  std::array<std::uintptr_t, steps> taken{};
  const auto top = reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0));
  const auto measure = [&](step which, task<exfat::result<void>> work) {
    on.dev.lowest = top;
    REQUIRE(wait(on.dev, and_sync(std::move(work), f.vol)));
    taken[which] = top - on.dev.lowest;
  };
  auto bytes = pattern(3, std::size_t{clusters} * 512);
  const auto data = [&](std::size_t size) {
    lease held = lease::borrow(bytes);
    held.commit(static_cast<std::uint32_t>(size));
    return held;
  };
  auto file = f.create("/long.bin");
  REQUIRE(file);
  measure(write_run, write(f.vol, *file, 0, data(bytes.size())));
  REQUIRE(f.put("/behind it.bin", pattern(4, 512)));
  measure(make_chain, write(f.vol, *file, bytes.size(), data(512)));
  CHECK_EQ(f.vol.stats().conversions, 1u);
  measure(grow_chain, write(f.vol, *file, bytes.size() + 512, data(bytes.size())));
  std::vector<std::uint64_t> bits(exfat::repair_bitmap_words(f.vol.geometry()));
  bool clean = false;
  measure(check, check_all(f.vol, bits, clean));
  CHECK(clean);
  clean = false;
  measure(repair, repair_all(f.vol, bits, clean));
  CHECK(clean);
  measure(cut, f.vol.truncate(*file, 512));
  REQUIRE(wait(on.dev, write(f.vol, *file, 512, data(bytes.size()))));
  measure(remove, f.vol.remove("/long.bin"));
  // Clusters in use that no file has: marks in the bitmap, behind the volume's own.
  const std::uint64_t map = f.vol.geometry().cluster_sector(2) * 512 + 8;
  REQUIRE(f.unmount());
  std::fill_n(on.media.begin() + static_cast<std::ptrdiff_t>(map), clusters / 8, std::byte{0xff});
  REQUIRE(f.mount());
  exfat::repair_report what;
  measure(free, repair_lost(f.vol, bits, what));
  CHECK(what.clusters_freed + 8 >= clusters);
  REQUIRE(f.unmount());
  return taken;
}

} // namespace

TEST_CASE("exfat stack: a file ten times as long takes no more stack") {
  const auto shorter = depths(90), longer = depths(900);
  for (std::size_t i = 0; i < steps; ++i) {
    std::printf("%s: %zu and %zu bytes of stack\n", names[i], std::size_t{shorter[i]},
                std::size_t{longer[i]});
    CHECK(shorter[i] != 0);
    // With GCC and no optimization repair() takes 2.2 KB more from between 600 and 900 clusters
    // on, and still no more than that with 1800.
    CHECK(longer[i] < shorter[i] + (i == repair ? 4096 : 1024));
  }
}
