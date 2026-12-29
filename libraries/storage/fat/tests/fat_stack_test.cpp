// The stack does not grow with a file's length. A task that ends without having waited resumes its
// caller on top of itself where symmetric transfer is no tail call (GCC without optimization, and
// with a debug build's), so a loop that awaits one for each cluster nests as deep as the file is
// long. The device notes how deep the stack is at each request; a file ten times as long may not
// make it deeper. Mirrored in libraries/storage/exfat/tests/exfat_stack_test.cpp: change both.
#include "harness.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vector>

namespace {
using namespace vtr;
using namespace vtr::fat::testing;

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
using volume = fat::volume<sounding_device, cache_sectors>;
using sounding_disk = disk_of<sounding_device>;

// `work`, and then a sync, so that the device is asked something before the stack is taken down.
task<fat::result<void>> and_sync(task<fat::result<void>> work, volume& on) {
  if (auto done = co_await std::move(work); !done)
    co_return done;
  co_return co_await on.sync();
}
task<fat::result<void>> write(volume& on, fat::file& to, std::uint64_t at, lease data) {
  auto wrote = co_await on.write(to, at, std::move(data));
  if (!wrote.first)
    co_return std::unexpected(wrote.first.error());
  co_return fat::result<void>{};
}
task<fat::result<void>> check_all(volume& on, std::span<std::uint64_t> bits, bool& clean) {
  const auto found = co_await fat::check(on, bits);
  if (!found)
    co_return std::unexpected(found.error());
  clean = found->clean();
  co_return fat::result<void>{};
}
task<fat::result<void>> repair_all(volume& on, std::span<std::uint64_t> bits, bool& clean) {
  const auto found = co_await fat::repair(on, bits);
  if (!found)
    co_return std::unexpected(found.error());
  clean = found->clean();
  co_return fat::result<void>{};
}
task<fat::result<void>> repair_shared(volume& on, std::span<std::uint64_t> bits,
                                      fat::repair_report& what) {
  const auto found =
      co_await fat::repair(on, bits, {.on_shared = fat::shared_clusters::copy}, &what);
  if (!found)
    co_return std::unexpected(found.error());
  co_return fat::result<void>{};
}
task<fat::result<void>> repair_lost(volume& on, std::span<std::uint64_t> bits,
                                    fat::repair_report& what) {
  const auto found = co_await fat::repair(on, bits, &what);
  if (!found)
    co_return std::unexpected(found.error());
  co_return fat::result<void>{};
}

enum step : std::size_t { write_file, longer, check, repair, copy, cut, remove, free, steps };
constexpr const char* names[] = {"a write",  "a longer file",        "check()",
                                 "repair()", "a repair that copies", "truncate()",
                                 "remove()", "a repair that frees"};

// The bytes of stack that each step took, with a file of `clusters` clusters.
std::array<std::uintptr_t, steps> depths(std::uint32_t clusters) {
  sounding_disk on(fat12_blocks, false);
  std::vector<std::byte> scratch(64 * 512);
  REQUIRE(wait(on.dev, fat::format(on.dev, std::span(scratch), {.sectors_per_cluster = 1})));
  fs<volume, sounding_disk> f(on);
  REQUIRE(f.mount());
  std::array<std::uintptr_t, steps> taken{};
  const auto top = reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0));
  const auto measure = [&](step which, task<fat::result<void>> work) {
    on.dev.lowest = top;
    REQUIRE(wait(on.dev, and_sync(std::move(work), f.vol)));
    taken[which] = top - on.dev.lowest;
  };
  auto bytes = pattern(3, std::size_t{clusters} * 512);
  const auto data = [&] {
    lease held = lease::borrow(bytes);
    held.commit(static_cast<std::uint32_t>(bytes.size()));
    return held;
  };
  auto file = f.create("/long.bin");
  REQUIRE(file);
  measure(write_file, write(f.vol, *file, 0, data()));
  measure(longer, write(f.vol, *file, bytes.size(), data()));
  std::vector<std::uint64_t> bits(fat::repair_bitmap_words(f.vol.geometry()));
  bool clean = false;
  measure(check, check_all(f.vol, bits, clean));
  CHECK(clean);
  clean = false;
  measure(repair, repair_all(f.vol, bits, clean));
  CHECK(clean);
  measure(cut, f.vol.truncate(*file, bytes.size()));
  // A second file with the same clusters: both prove them.
  REQUIRE(f.put("/twin.bin", pattern(3, 512)));
  const auto one = f.stat("/long.bin"), other = f.stat("/twin.bin");
  REQUIRE(one && other);
  REQUIRE(f.unmount());
  std::byte* const from = &on.media[static_cast<std::size_t>(one->where().lba) * 512];
  std::byte* const to = &on.media[static_cast<std::size_t>(other->where().lba) * 512];
  std::copy_n(from + one->where().offset + 26, 6, to + other->where().offset + 26);
  REQUIRE(f.mount());
  fat::repair_report what;
  measure(copy, repair_shared(f.vol, bits, what));
  CHECK_EQ(what.files_copied, 1u);
  measure(remove, f.vol.remove("/long.bin"));
  // And one whose entry is gone, with its clusters still in use.
  REQUIRE(f.put("/LOST.BIN", bytes));
  const auto lost = f.stat("/LOST.BIN");
  REQUIRE(lost);
  REQUIRE(f.unmount());
  on.media[static_cast<std::size_t>(lost->where().lba) * 512 + lost->where().offset] =
      std::byte{0xe5};
  REQUIRE(f.mount());
  measure(free, repair_lost(f.vol, bits, what));
  CHECK_EQ(what.clusters_freed, clusters);
  REQUIRE(f.unmount());
  return taken;
}

} // namespace

TEST_CASE("fat stack: a file ten times as long takes no more stack") {
  const auto shorter = depths(90), longer = depths(900);
  for (std::size_t i = 0; i < steps; ++i) {
    std::printf("%s: %zu and %zu bytes of stack\n", names[i], std::size_t{shorter[i]},
                std::size_t{longer[i]});
    CHECK(shorter[i] != 0);
    CHECK(longer[i] < shorter[i] + 1024);
  }
}
