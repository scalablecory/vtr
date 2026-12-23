// The bus's own cost: the processor's time for one register read and for one frame of 1,536
// bytes from a FIFO, over a controller that completes each request at the next poll and
// copies nothing. The wire takes far longer: about 4 us for a CMD52's 96 bits and 123 us
// for the frame at 25 MHz and 4 bits.
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sdio/bus.hpp>
#include <vtr/sdio/testing/sim_io_card.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;
namespace testing = sdio::testing;

namespace {

// The simulated controller until the card is started, then one that answers everything.
struct quick_host : testing::sim_io_host {
  using sim_io_host::sim_io_host;
  bool quick = false;
  intrusive_list<sd::request> asked;

  void submit(sd::request& r) noexcept {
    if (quick)
      asked.push_back(r);
    else
      sim_io_host::submit(r);
  }
  bool poll() noexcept {
    if (!quick)
      return sim_io_host::poll();
    sd::request* r = asked.pop_front();
    if (r == nullptr)
      return false;
    r->response[0] = 0x1000;
    r->status = {};
    if (r->data == sd::data_direction::read)
      r->buffer.append(r->blocks * r->block_size);
    r->on_complete(*r);
    return true;
  }
};

struct rig {
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  testing::sim_io_card card;
  quick_host host{card};
  sdio::bus<quick_host> bus{ex, host};
  fixed_buffer_pool<2048, 1> pool;

  rig() {
    run(open(*this));
    host.quick = true;
  }
  static task<void> open(rig& r) {
    (void)co_await r.bus.start();
    (void)co_await r.bus.function(2).enable({});
  }
  void run(task<void> t) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    while (!hook.done) {
      bool progress = host.poll();
      progress |= ex.fire_timers() > 0;
      progress |= ex.run_ready(16) > 0;
      if (!progress)
        world.wait(ex.next_timer());
    }
  }
};

task<void> read_register(rig& r) {
  const auto got = co_await r.bus.function(2).read_byte(1);
  bench::do_not_optimize(got);
}
task<void> read_frame(rig& r) {
  const auto got = co_await r.bus.function(2).read(testing::fifo_address, sdio::addressing::fixed,
                                                   1536, r.pool.try_acquire());
  bench::do_not_optimize(got.status);
}

} // namespace

BENCHMARK("sdio: read a register (bus, controller that answers at once)", n) {
  rig r;
  for (std::uint64_t i = 0; i < n; ++i)
    r.run(read_register(r));
}

BENCHMARK("sdio: read a 1,536-byte frame (bus, controller that answers at once)", n) {
  rig r;
  for (std::uint64_t i = 0; i < n; ++i)
    r.run(read_frame(r));
}

VTR_BENCH_MAIN
