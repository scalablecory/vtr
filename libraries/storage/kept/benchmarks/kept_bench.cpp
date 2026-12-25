// What a load and a save cost beside the medium: two reads, the checksums, and the memory
// device's own work, whose times are set to zero. No number of a disk or of a flash part.
#include <vtr/bench/bench.hpp>
#include <vtr/block/memory_device.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/flash/memory_device.hpp>
#include <vtr/kept/value.hpp>
#include <vtr/sim/world.hpp>

#include <array>
#include <vector>

using namespace vtr;

namespace {

using settings = std::array<std::uint32_t, 16>;

struct rig {
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
};

// The devices answer at once, so nothing here waits: without a turn of the loop between two
// calls, GCC's stack grows with each await unless it optimizes for speed.
task<void> save_n(auto& kept, exec::executor& ex, std::uint64_t n) {
  co_await kept.claim();
  settings now{};
  for (std::uint64_t i = 0; i < n; ++i) {
    now[0] = static_cast<std::uint32_t>(i + 1);
    co_await kept.save(now);
    co_await ex.yield();
  }
}
task<void> load_n(auto& kept, exec::executor& ex, std::uint64_t n) {
  co_await kept.claim();
  co_await kept.save(settings{1});
  for (std::uint64_t i = 0; i < n; ++i) {
    const settings now = co_await kept.load_or(settings{});
    bench::do_not_optimize(now);
    co_await ex.yield();
  }
}

template <class Work>
void on_blocks(Work work) {
  rig r;
  std::vector<std::byte> media(16 * 512);
  block::memory_device<> disk({.volatile_cache = false}, media, {}, {});
  auto kept = kept::value<settings>(disk, {.at = 0, .name = "bench"});
  exec::run(r.ex, work(kept, r.ex), disk);
}
template <class Work>
void in_flash(Work work) {
  rig r;
  std::vector<std::byte> cells(2 * 4096, std::byte{0xff});
  std::vector<flash::unit_state> units(cells.size() / 16, flash::unit_state::erased);
  flash::memory_device chip(r.ex, cells, units,
                            {.program_unit = 16, .page_time = {}, .erase_time = {}});
  auto kept = kept::value<settings>(chip, {.name = "bench"});
  exec::run(r.ex, work(kept, r.ex), r.world);
}

} // namespace

BENCHMARK("kept: load 64 bytes from blocks (memory device)", n) {
  on_blocks([n](auto& kept, auto& ex) { return load_n(kept, ex, n); });
}
BENCHMARK("kept: save 64 bytes on blocks (memory device)", n) {
  on_blocks([n](auto& kept, auto& ex) { return save_n(kept, ex, n); });
}
BENCHMARK("kept: load 64 bytes from flash (memory device)", n) {
  in_flash([n](auto& kept, auto& ex) { return load_n(kept, ex, n); });
}
BENCHMARK("kept: save 64 bytes in flash (memory device)", n) {
  in_flash([n](auto& kept, auto& ex) { return save_n(kept, ex, n); });
}

VTR_BENCH_MAIN
