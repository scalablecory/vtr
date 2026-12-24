// sdhci example: the driver brings up the register model of an SD Host Controller with a
// simulated SDHC card in its slot; the card driver identifies the card and reads block 0.
#include "sim_sdhci.hpp"

#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sd/card.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;
using drv_t = sdhci::host<sdhci::testing::sim_sdhci<>::space::bus_type>;
using card_t = sd::card<drv_t, exec::executor>;

namespace {
task<void> read_boot_block(card_t& c, buffer_pool& pool, bool& ok) {
  if (!co_await c.init({}))
    co_return;
  auto r = co_await c.read_blocks(0, 1, pool.try_acquire());
  ok = r.status && r.buffer.bytes()[0] == std::byte{0xeb};
}
// A failed read throws (decision 0096): io_failure from the card or the controller.
task<void> demo(card_t& c, buffer_pool& pool, bool& ok) {
  try {
    co_await read_boot_block(c, pool, ok);
  } catch (const vtr::failure&) {
    ok = false;
  }
}
} // namespace

int main() {
  sd::testing::sim_card sc;
  sc.block(0)[0] = std::byte{0xeb}; // a boot sector's jump
  sdhci::testing::sim_sdhci dev(sc);
  sim::world w;
  sim::virtual_clock clock{w};
  drv_t drv;
  if (!drv.init(dev.bus(), time::clock_ref(clock)))
    return 1;
  exec::executor ex{time::clock_ref(clock)};
  card_t card(drv, ex);
  fixed_buffer_pool<1024, 2> pool;
  bool ok = false, done = false;
  struct hook_t : detached_hook {
    bool* done;
  } hook;
  hook.done = &done;
  hook.on_done = [](detached_hook* h) noexcept { *static_cast<hook_t*>(h)->done = true; };
  if (!start_detached(demo(card, pool, ok), &hook)) // no memory for its frame
    return 1;
  while (!done) {
    bool p = ex.fire_timers() > 0;
    p |= ex.run_ready(16) > 0;
    p |= dev.step();
    p |= drv.poll();
    if (!p)
      w.wait(ex.next_timer());
  }
  std::printf("sdhci: spec %u, base clock %u Hz; card of %llu blocks at %u Hz; block 0 %s\n",
              drv.spec_version(), drv.base_clock(),
              static_cast<unsigned long long>(card.info().blocks), card.info().clock_hz,
              ok ? "read" : "FAILED");
  return ok ? 0 : 1;
}
