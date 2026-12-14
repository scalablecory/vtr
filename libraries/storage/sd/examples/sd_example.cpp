// sd example: a simulated SDHC card behind the simulated host; the card driver identifies
// it, writes a block and reads it back.
#include <cstdio>
#include <cstring>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sd/card.hpp>
#include <vtr/sd/testing/sim_card.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;
using card_t = sd::card<sd::testing::sim_host, exec::executor>;

namespace {
task<void> round_trip(card_t& c, buffer_pool& pool, bool& ok) {
  if (!co_await c.init({}))
    co_return;
  lease w = pool.try_acquire();
  std::memcpy(w.append(512).data(), "hello, card", 12);
  if (!(co_await c.write_blocks(7, std::move(w))).status)
    co_return;
  auto r = co_await c.read_blocks(7, 1, pool.try_acquire());
  ok = r.status && std::memcmp(r.buffer.bytes().data(), "hello, card", 12) == 0;
}
// A failed request throws (decision 0096): io_failure from the card, state_conflict
// before init; canceled stays a value.
task<void> demo(card_t& c, buffer_pool& pool, bool& ok) {
  try {
    co_await round_trip(c, pool, ok);
  } catch (const vtr::failure&) {
    ok = false;
  }
}
} // namespace

int main() {
  sim::world w;
  sim::virtual_clock clock{w};
  exec::executor ex{time::clock_ref(clock)};
  sd::testing::sim_card sc;
  sd::testing::sim_host host(sc);
  card_t card(host, ex);
  fixed_buffer_pool<1024, 2> pool;
  bool ok = false, done = false;
  struct hook_t : detached_hook {
    bool* done;
  } hook;
  hook.done = &done;
  hook.on_done = [](detached_hook* h) noexcept { *static_cast<hook_t*>(h)->done = true; };
  start_detached(demo(card, pool, ok), &hook);
  while (!done) {
    bool p = ex.fire_timers() > 0;
    p |= ex.run_ready(16) > 0;
    p |= host.poll();
    if (!p)
      w.wait(ex.next_timer());
  }
  std::printf("sd: %llu blocks, RCA %04x, %u-bit bus at %u Hz; block 7 round trip %s\n",
              static_cast<unsigned long long>(card.info().blocks), card.info().rca,
              card.info().bus_width, card.info().clock_hz, ok ? "ok" : "FAILED");
  return ok ? 0 : 1;
}
