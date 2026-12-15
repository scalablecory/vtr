// multiqueue-echo's per-core loop (echo.hpp) on a hosted executor: its pool-empty wait,
// and the turn-around of an echo datagram.
#include "../echo.hpp"

#include <array>
#include <vtr/coro/detached.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

// A pool that stays empty, and stops the loop once it has been asked more than a
// thousand times at one instant of virtual time (a spin: the loop never suspends).
struct empty_pool {
  sim::world* w;
  io::cancel_source* stop;
  unsigned asks = 0, asks_now = 0;
  time::instant at{};
  bool spun = false;
  lease try_acquire() {
    ++asks;
    if (w->now() != at) {
      at = w->now();
      asks_now = 0;
    }
    if (++asks_now > 1000) {
      spun = true;
      stop->request_cancel();
    }
    return {};
  }
};

// A queue the loop never reaches (the pool is empty).
struct idle_queue {
  io::mac_address mac() const { return {}; }
  io::testing::ready<io::completion<std::size_t>> receive(lease l, io::cancel_token) {
    return {{std::unexpected(io::error::closed), std::move(l)}};
  }
  io::outcome<void> try_transmit(lease) { return {}; }
};

// Every other timer the core has armed: more than the bounded heap the executor once had.
task<void> sleeper(exec::executor& ex, io::cancel_token stop) {
  (void)co_await ex.sleep_for(time::seconds(100), stop);
}

} // namespace

TEST_CASE("mq-echo: with the pool empty the loop asks once a millisecond, not in a spin") {
  // The pool-empty sleep once returned at once when the executor's timer heap was full,
  // and the loop asked the pool again as fast as the core (13f). Arming cannot fail now
  // (decision 0093); 300 other timers are armed to show the wait holds with many.
  sim::world w;
  sim::virtual_clock clock{w};
  exec::executor ex{time::clock_ref(clock)};
  io::cancel_source stop;
  for (int i = 0; i < 300; ++i)
    ex.spawn(sleeper(ex, stop.token()));
  empty_pool pool{&w, &stop};
  idle_queue q;
  mq_echo::counts c;
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(mq_echo::echo(ex, q, pool, c, [] {}, stop.token()), &hook);
  const time::instant end = w.now() + time::milliseconds(100);
  while (!hook.done && w.now() < end) {
    bool progress = ex.fire_timers() > 0;
    progress |= ex.run_ready(16) > 0;
    if (progress)
      continue;
    const time::instant d = ex.next_timer();
    if (d == time::instant::max())
      break;
    w.wait(std::min(d, end));
  }
  stop.request_cancel();
  while (ex.run_ready(512) > 0) {
  }
  CHECK(!pool.spun);
  CHECK(hook.done);
  CHECK(c.pool_empty >= 99u);
  CHECK(c.pool_empty <= 102u);
  CHECK_EQ(ex.stats().live_tasks, 0u);
}

TEST_CASE("mq-echo: an echo datagram is turned around in place, a stop datagram reported") {
  std::array<std::byte, 14 + 20 + 8> f{};
  auto set16 = [&](std::size_t at, std::uint16_t v) {
    f[at] = std::byte(v >> 8);
    f[at + 1] = std::byte(v & 0xff);
  };
  set16(12, 0x0800);
  f[14] = std::byte{0x45};
  f[14 + 9] = std::byte{17};
  const std::array<std::uint8_t, 4> peer = {192, 168, 100, 1};
  for (int i = 0; i < 4; ++i) {
    f[14 + 12 + i] = std::byte{peer[i]};
    f[14 + 16 + i] = std::byte{mq_echo::our_ip[i]};
  }
  set16(34, 5000);
  set16(36, mq_echo::echo_port);
  mq_echo::counts c;
  CHECK(mq_echo::turn_around(f, io::mac_address{}, c) == mq_echo::verdict::reply);
  CHECK_EQ(c.echoed, 1u);
  CHECK(mq_echo::be16(&f[34]) == mq_echo::echo_port); // ports swapped
  CHECK(mq_echo::be16(&f[36]) == 5000);
  CHECK(f[14 + 16] == std::byte{192} && f[14 + 19] == std::byte{1}); // to the peer
  set16(36, mq_echo::stop_port);
  set16(34, 5000);
  for (int i = 0; i < 4; ++i) // to us again
    f[14 + 16 + i] = std::byte{mq_echo::our_ip[i]};
  CHECK(mq_echo::turn_around(f, io::mac_address{}, c) == mq_echo::verdict::stop);
}
