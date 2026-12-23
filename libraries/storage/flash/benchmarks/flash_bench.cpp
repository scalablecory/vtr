// The memory device's cost per operation: what a test or a simulation over it pays. No
// number of a flash part; the parts' times are virtual here and set to zero.
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/flash/memory_device.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>

#include <vector>

using namespace vtr;

namespace {
struct rig {
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  std::vector<std::byte> media = std::vector<std::byte>(16 * 4096);
  std::vector<flash::unit_state> units = std::vector<flash::unit_state>(16 * 256);
  flash::memory_device device{
      ex, media, units, {.program_unit = 16, .page_time = {}, .erase_time = {}}};
  fixed_buffer_pool<4096, 2> pool;

  void run(task<void> t) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    while (!hook.done)
      ex.run_ready(16);
  }
};

task<void> cycle(rig& r, std::uint64_t unit) {
  (void)co_await r.device.erase(unit * 4096, 4096);
  lease data = r.pool.try_acquire();
  data.append(4096);
  auto done = co_await r.device.program(unit * 4096, std::move(data));
  bench::do_not_optimize(done.status);
}
task<void> read_one(rig& r, std::uint64_t unit) {
  auto got = co_await r.device.read(unit * 4096, 4096, r.pool.try_acquire());
  bench::do_not_optimize(got.status);
}
} // namespace

BENCHMARK("flash: erase a 4 KiB unit and program its 16 pages (memory device)", n) {
  rig r;
  for (std::uint64_t i = 0; i < n; ++i)
    r.run(cycle(r, i % 16));
}

BENCHMARK("flash: read 4 KiB (memory device)", n) {
  rig r;
  for (std::uint64_t unit = 0; unit < 16; ++unit)
    r.run(cycle(r, unit));
  for (std::uint64_t i = 0; i < n; ++i)
    r.run(read_one(r, i % 16));
}

VTR_BENCH_MAIN
