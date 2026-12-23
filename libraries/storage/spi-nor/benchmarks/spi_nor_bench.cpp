// The driver's own cost: the processor's time for one page read and for one page programmed,
// with the simulated controller and the model of the part, whose times are virtual. The
// bus and a real part take far longer (42 us for a page at 50 MHz, some 400 us to program
// one). The SFDP reader's cost for a whole table.
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/spi/sim.hpp>
#include <vtr/spi_nor/device.hpp>
#include <vtr/spi_nor/testing/model.hpp>
#include <vtr/spi_nor/testing/sfdp_image.hpp>

#include <vector>

using namespace vtr;

namespace {

constexpr spi_nor::testing::sfdp_facts facts{
    .bytes = 65536, .erases = {{{12, 0x20, {2, 1}}, {16, 0xd8, {18, 1}}, {}, {}}}};
constexpr spi_nor::duration_range soon{time::microseconds(1), time::microseconds(1)};

struct rig {
  using controller = spi::sim::controller<1>;
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  spi_nor::testing::sfdp_image table{facts};
  std::vector<std::byte> media = std::vector<std::byte>(65536);
  spi_nor::testing::model chip{
      time::clock_ref(clock),
      media,
      {.sfdp = table.bytes(),
       .chip = {.bytes = 65536,
                .page_takes = soon,
                .erases = {{{4096, 0x20, 0, soon}, {65536, 0xd8, 0, soon}, {}, {}}}}}};
  controller bus;
  controller::device_type line = *bus.attach({.max_hz = 50'000'000});
  fixed_buffer_pool<320, 1> bounce;
  fixed_buffer_pool<4096, 1> pool;
  spi_nor::device<controller::device_type, fixed_buffer_pool<320, 1>> part{ex, line, bounce};

  rig() {
    bus.connect(0, &chip);
    run(open(*this));
  }
  static task<void> open(rig& r) { (void)co_await r.part.open(); }
  void run(task<void> t) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    while (!hook.done) {
      bus.advance_to(world.now());
      bool progress = bus.poll();
      progress |= ex.fire_timers() > 0;
      progress |= ex.run_ready(16) > 0;
      if (!progress)
        world.wait(std::min(ex.next_timer(), bus.next_due()));
    }
  }
};

task<void> read_page(rig& r) {
  auto got = co_await r.part.read(0, 256, r.pool.try_acquire());
  bench::do_not_optimize(got.status);
}
task<void> program_page(rig& r) {
  lease data = r.pool.try_acquire();
  data.append(256);
  auto done = co_await r.part.program(0, std::move(data));
  bench::do_not_optimize(done.status);
}

} // namespace

BENCHMARK("spi_nor: read a 256-byte page (driver, simulated bus and part)", n) {
  rig r;
  for (std::uint64_t i = 0; i < n; ++i)
    r.run(read_page(r));
}

BENCHMARK("spi_nor: program a 256-byte page (driver, simulated bus and part)", n) {
  rig r;
  for (std::uint64_t i = 0; i < n; ++i)
    r.run(program_page(r));
}

BENCHMARK("spi_nor: read a part's SFDP table (no I/O)", n) {
  const spi_nor::testing::sfdp_image image(facts);
  for (std::uint64_t i = 0; i < n; ++i) {
    spi_nor::sfdp_reader reader;
    while (const auto want = reader.next())
      reader.feed(image.bytes().subspan(want->address, want->bytes));
    bench::do_not_optimize(reader.description());
  }
}

VTR_BENCH_MAIN
