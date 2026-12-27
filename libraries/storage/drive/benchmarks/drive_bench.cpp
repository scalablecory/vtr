// What a drive's calls cost beside the disk: over FAT on a disk in memory, whose requests end at
// once. "Closed" is with finding, mounting and unmounting the volume. No number of a card.
#include <vtr/bench/bench.hpp>
#include <vtr/block/memory_device.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/fat/drive.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

using namespace vtr;

namespace {

using device = block::memory_device<>;

constexpr const char* path = "/bench.txt";
constexpr std::string_view text =
    "sixty-four bytes of settings, or a line of a log with a newline\n";
static_assert(text.size() == 64);

template <class Disk>
struct rig {
  explicit rig(std::size_t bytes) : media(bytes) {
    exec::run(drive.erase_and_format(), disk);
    exec::run(drive.keep(path, text), disk);
  }
  std::vector<std::byte> media;
  Disk disk{{.volatile_cache = false}, media, {}, {}};
  fat::drive<Disk> drive{disk};
};

void keep_n(bool open, std::uint64_t n) {
  rig<device> on(8 << 20);
  if (open)
    exec::run(on.drive.open(), on.disk);
  for (std::uint64_t i = 0; i < n; ++i)
    exec::run(on.drive.keep(path, text), on.disk);
}
void load_n(bool open, std::uint64_t n) {
  rig<device> on(8 << 20);
  if (open)
    exec::run(on.drive.open(), on.disk);
  std::array<char, 64> memory;
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(exec::run(on.drive.load(path, memory), on.disk));
}

// 32 GB, of which the memory has the beginning, with the tables and the first files, and the end.
// Between them a read finds zeros, for a format looks there first, and a write is out of the
// memory's range, and fails.
struct big_disk : device {
  static constexpr std::uint64_t blocks = 62'500'000, at_the_end = 8192, longest_read = 2048;
  using device::device;
  [[nodiscard]] io::block_geometry geometry() const noexcept {
    io::block_geometry shape = device::geometry();
    shape.block_count = blocks;
    return shape;
  }
  auto read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease into,
                   io::cancel_token stop = {}) noexcept {
    const std::uint64_t held = device::geometry().block_count - at_the_end;
    const bool is_between = lba >= held && lba < blocks - at_the_end;
    return device::read_blocks(is_between ? held - longest_read : in_memory(lba), count,
                               std::move(into), stop);
  }
  auto write_blocks(std::uint64_t lba, vtr::lease from, io::cancel_token stop = {},
                    io::block_write how = {}) noexcept {
    return device::write_blocks(in_memory(lba), std::move(from), stop, how);
  }

private:
  [[nodiscard]] std::uint64_t in_memory(std::uint64_t lba) const noexcept {
    return lba < blocks - at_the_end ? lba : lba - blocks + device::geometry().block_count;
  }
};

} // namespace

BENCHMARK("drive: keep 64 bytes, open (memory device)", n) { keep_n(true, n); }
BENCHMARK("drive: keep 64 bytes, closed (memory device)", n) { keep_n(false, n); }
BENCHMARK("drive: load 64 bytes, open (memory device)", n) { load_n(true, n); }
BENCHMARK("drive: load 64 bytes, closed (memory device)", n) { load_n(false, n); }
// On a closed drive each call reads the whole table; on an open one only the first does.
BENCHMARK("drive: free_bytes of 32 GB of FAT32, closed (memory device)", n) {
  rig<big_disk> on(64 << 20);
  for (std::uint64_t i = 0; i < (bench::smoke() ? std::min<std::uint64_t>(n, 10) : n); ++i)
    bench::do_not_optimize(exec::run(on.drive.free_bytes(), on.disk));
}

VTR_BENCH_MAIN
