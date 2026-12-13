// The card driver's cost per request over the simulated host and card: a 4 KiB read
// (CMD18, eight blocks, CMD12) and the register parsers. The simulated card's own work is
// part of the time: a ceiling for the driver, not a card's number.
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sd/card.hpp>
#include <vtr/sd/testing/sim_card.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;

namespace {
using card_t = sd::card<sd::testing::sim_host, exec::executor>;

struct rig {
  sim::world w;
  sim::virtual_clock clock{w};
  exec::fixed_executor<16> ex{time::clock_ref(clock)};
  sd::testing::sim_card sc;
  sd::testing::sim_host host{sc};
  card_t card{host, ex};
  fixed_buffer_pool<4096, 2> pool;
  rig() {
    io::result<void> r = std::unexpected(io::error::closed);
    run(init(card, r));
  }
  static task<void> init(card_t& c, io::result<void>& out) { out = co_await c.init({}); }
  void run(task<void> t) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    while (!hook.done) {
      bool p = ex.fire_timers() > 0;
      p |= ex.run_ready(16) > 0;
      p |= host.poll();
      if (!p)
        w.wait(ex.next_timer());
    }
  }
};

task<void> read8(card_t& c, buffer_pool& pool, std::uint64_t lba) {
  auto r = co_await c.read_blocks(lba, 8, pool.try_acquire());
  bench::do_not_optimize(r.status);
}
} // namespace

BENCHMARK("sd: 4 KiB read (CMD18, 8 blocks, CMD12; driver and simulated card)", n) {
  rig r;
  for (std::uint64_t i = 0; i < n; ++i)
    r.run(read8(r.card, r.pool, (i * 8) % 4000));
}

BENCHMARK("sd: parse_csd and parse_cid", n) {
  std::array<std::uint32_t, 4> csd{0, 0x3b370000u, 0x5b590000u, 0x400e0032u};
  for (std::uint64_t i = 0; i < n; ++i) {
    csd[1] ^= static_cast<std::uint32_t>(i & 0xff) << 16;
    bench::do_not_optimize(sd::parse_csd(csd));
    bench::do_not_optimize(sd::parse_cid(csd));
  }
}

VTR_BENCH_MAIN
