// What a drive's calls cost beside the disk: over FAT on a disk in memory, whose requests end at
// once. "Closed" is with finding, mounting and unmounting the volume. No number of a card.
#include <vtr/bench/bench.hpp>
#include <vtr/block/memory_device.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/fat/drive.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

using namespace vtr;

namespace {

using device = block::memory_device<>;

constexpr const char* path = "/bench.txt";
constexpr std::string_view text =
    "sixty-four bytes of settings, or a line of a log with a newline\n";
static_assert(text.size() == 64);

struct rig {
  rig() {
    exec::run(drive.erase_and_format(), disk);
    exec::run(drive.keep(path, text), disk);
  }
  std::vector<std::byte> media = std::vector<std::byte>(8 << 20);
  device disk{{.volatile_cache = false}, media, {}, {}};
  fat::drive<device> drive{disk};
};

void keep_n(bool open, std::uint64_t n) {
  rig on;
  if (open)
    exec::run(on.drive.open(), on.disk);
  for (std::uint64_t i = 0; i < n; ++i)
    exec::run(on.drive.keep(path, text), on.disk);
}
void load_n(bool open, std::uint64_t n) {
  rig on;
  if (open)
    exec::run(on.drive.open(), on.disk);
  std::array<char, 64> memory;
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(exec::run(on.drive.load(path, memory), on.disk));
}

} // namespace

BENCHMARK("drive: keep 64 bytes, open (memory device)", n) { keep_n(true, n); }
BENCHMARK("drive: keep 64 bytes, closed (memory device)", n) { keep_n(false, n); }
BENCHMARK("drive: load 64 bytes, open (memory device)", n) { load_n(true, n); }
BENCHMARK("drive: load 64 bytes, closed (memory device)", n) { load_n(false, n); }

VTR_BENCH_MAIN
