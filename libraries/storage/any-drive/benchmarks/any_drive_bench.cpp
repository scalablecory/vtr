// What it costs a call to look which file system is there: beside `drive_bench`, which measures the
// same calls on fat::drive. The disk is in memory, and its requests end at once.
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>
#include <vtr/any_drive/any_drive.hpp>
#include <vtr/bench/bench.hpp>
#include <vtr/block/memory_device.hpp>
#include <vtr/exec/run.hpp>

using namespace vtr;

namespace {

using device = block::memory_device<>;

constexpr const char* path = "/bench.txt";
constexpr std::string_view text =
    "sixty-four bytes of settings, or a line of a log with a newline\n";
static_assert(text.size() == 64);

// A disk with the file on it.
template <class Drive>
struct rig {
  explicit rig(bool open) {
    exec::run(drive.erase_and_format(), disk);
    exec::run(drive.keep(path, text), disk);
    if (open)
      exec::run(drive.open(), disk);
  }
  std::vector<std::byte> media = std::vector<std::byte>(8 << 20);
  device disk{{.volatile_cache = false}, media, {}, {}};
  Drive drive{disk};
};

template <class Drive>
void load_n(bool open, std::uint64_t n) {
  rig<Drive> on(open);
  std::array<char, 64> memory;
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(exec::run(on.drive.load(path, memory), on.disk));
}

} // namespace

BENCHMARK("any_drive: load 64 bytes, open (memory device)", n) {
  load_n<any_drive<device>>(true, n);
}
BENCHMARK("any_drive: load 64 bytes, closed (memory device)", n) {
  load_n<any_drive<device>>(false, n);
}
BENCHMARK("fat::drive: load 64 bytes, open (memory device)", n) {
  load_n<fat::drive<device>>(true, n);
}
BENCHMARK("fat::drive: load 64 bytes, closed (memory device)", n) {
  load_n<fat::drive<device>>(false, n);
}

VTR_BENCH_MAIN
