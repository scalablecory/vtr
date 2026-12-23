// sdio example: a card started, a function enabled, a register written, a FIFO read when the
// card's interrupt says that there is something in it. The card and the controller are the
// simulated ones, in virtual time; on a board `host` is the board's controller (hal/sdhci),
// polled from its interrupt, and the rest is the same.
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sdio/bus.hpp>
#include <vtr/sdio/testing/sim_io_card.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;
namespace sim_card = sdio::testing;

namespace {

template <sdio::host_controller Host>
task<bool> receive(sdio::bus<Host>& bus, buffer_pool& pool) {
  (void)co_await bus.start(); // throws: no card, or one the bus cannot use
  const sdio::card_info& card = bus.info();
  std::printf("sdio: card %04x:%04x, %u bits at %u kHz\n", card.manufacturer, card.product,
              card.bus_width, static_cast<unsigned>(card.clock_hz / 1000));

  auto radio = bus.function(2);
  (void)co_await radio.enable({.block_size = 512});
  const auto pending = co_await bus.wait_interrupt(static_cast<std::uint8_t>(1u << radio.number()));
  if (!pending) // canceled: not in this example, which has no token
    co_return false;
  auto frame = co_await radio.read(sim_card::fifo_address, sdio::addressing::fixed, 1400,
                                   pool.try_acquire());
  (void)co_await radio.write_byte(sim_card::cause_address, 1); // the interrupt's cause
  co_return frame.buffer.size() == 1400;
}

task<void> run(sdio::bus<sim_card::sim_io_host>& bus, buffer_pool& pool, bool& ok) {
  try {
    ok = co_await receive(bus, pool);
  } catch (const vtr::failure& failed) {
    std::printf("sdio: %s\n", failed.what());
  }
}

} // namespace

int main() {
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  sim_card::sim_io_card card;
  sim_card::sim_io_host host(card);
  sdio::bus bus(ex, host);
  fixed_buffer_pool<2048, 1> pool;

  card.functions[2].fifo_out.assign(1400, 7);
  card.functions[2].cause = true;
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  bool ok = false;
  start_detached(run(bus, pool, ok), &hook);
  while (!hook.done) {
    bool progress = host.poll();
    progress |= ex.fire_timers() > 0;
    progress |= ex.run_ready(16) > 0;
    if (!progress)
      world.wait(ex.next_timer());
  }
  std::printf("sdio: %s\n", ok ? "read a frame" : "failed");
  return ok ? 0 : 1;
}
