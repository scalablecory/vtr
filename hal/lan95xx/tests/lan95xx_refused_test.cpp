// What a coroutine frame that is refused does to lan95xx::device. Each case is run again and
// again with the default pool emptied one turn of the loop later, so that every frame taken on
// the way is refused once; afterwards the device has to work as before.
#include <optional>
#include <utility>
#include <vtr/allocators/testing/refused_frames.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/lan95xx/testing/sim_lan95xx.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/enumerate.hpp>

using namespace vtr;
using lan95xx::testing::lan95xx_model;

namespace {

constexpr int never = 1 << 30;

// A device on a simulated bus, whose run() empties the default pool at its turn `empty_at`, for
// `empty_for`.
struct bed {
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  usb::testing::sim_host hc;
  lan95xx_model fn;
  fixed_buffer_pool<2048, 4> pool;
  usb::device on;
  lan95xx::function found{};
  lan95xx::device<usb::testing::sim_host, exec::executor, 8> nic{hc, ex};
  io::cancel_source stop;
  int empty_at = never;
  time::duration empty_for = time::seconds(1000);
  int turns = 0; // of the last run()
  std::optional<refused_frames::emptied_pool> empty;

  bed() { hc.attach(&fn); }
  ~bed() {
    hc.shutdown();
    CHECK(fn.violations.empty());
  }

  // False if `t` does not end, or spins.
  bool run(task<void> t) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    time::instant refill = time::instant::max();
    for (turns = 0; !hook.done; ++turns) {
      if (turns == 200'000)
        return false;
      if (turns == empty_at) {
        empty.emplace();
        refill = world.now() + empty_for;
      }
      if (world.now() >= refill)
        empty.reset();
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(32) > 0;
      progress |= hc.poll();
      if (progress)
        continue;
      const time::instant next = ex.next_timer();
      if (next == time::instant::max())
        return false;
      world.wait(next);
    }
    empty.reset();
    empty_at = never;
    return true;
  }

  static task<void> enumerated(bed& x) {
    const auto speed = co_await usb::reset_root_port(x.hc, x.ex, {});
    lease buf = x.pool.try_acquire();
    CHECK((co_await usb::enumerate(x.hc, x.ex, *speed, 1, buf, x.on, {})).has_value());
    CHECK((co_await usb::read_configuration(x.hc, x.ex, x.on, 0, buf, {})).has_value());
    x.found = *lan95xx::find_function(buf.bytes());
  }
  // `out_refused`: start() ended because a frame was refused.
  static task<void> started(bed& x, bool& out_refused) {
    out_refused = false;
    try {
      CHECK((co_await x.nic.start(x.on, x.found, x.pool.try_acquire(), {})).has_value());
    } catch (const vtr::out_of_space&) {
      out_refused = true;
    }
  }
  static task<void> detached(bed& x) { CHECK((co_await x.nic.detach({})).has_value()); }
};

TEST_CASE("lan95xx refused: a start that is refused a frame leaves a device to start again") {
  int refused = 0, at = 0;
  for (bool reached = true; reached; ++at) {
    bed x;
    REQUIRE(x.run(bed::enumerated(x)));
    x.empty_at = at;
    bool out = false;
    REQUIRE(x.run(bed::started(x, out)));
    reached = x.turns > at;
    refused += out;
    CHECK_EQ(x.nic.ready(), !out);
    REQUIRE(x.run(bed::started(x, out)));
    CHECK(!out);
    CHECK(x.nic.ready() && x.nic.link_up() && x.nic.idle());
    CHECK_EQ(x.pool.available(), x.pool.count() - 1); // the one that start() keeps
  }
  CHECK(at > 100);
  // With Clang the frame of one register access is free again for the next: few are refused.
  CHECK(refused > 10);
}

// A halted interrupt endpoint, and a cable that is pulled and put back.
task<void> events(bed& x) {
  const auto pause = [&x](std::int64_t ms) {
    return io::pause_until(x.ex, x.ex.now() + time::milliseconds(ms), {});
  };
  co_await pause(250);
  x.fn.halted_notify = true;
  co_await pause(250);
  x.fn.set_cable(false);
  co_await pause(1700); // the pool is empty for a second of it, at most
  CHECK(!x.nic.link_up());
  x.fn.set_cable(true);
  co_await pause(1700);
  CHECK(x.nic.link_up());
  CHECK_EQ(x.fn.halts_cleared, 1u);
  x.stop.request_cancel();
}
task<void> run_through(bed& x) { co_await when_all(x.nic.run(x.stop.token()), events(x)); }

TEST_CASE("lan95xx refused: run() refused a frame follows the link all the same") {
  std::uint64_t refused = 0;
  int at = 0;
  for (bool reached = true; reached; ++at) {
    bed x;
    REQUIRE(x.run(bed::enumerated(x)));
    bool out = false;
    REQUIRE(x.run(bed::started(x, out)));
    x.empty_at = at;
    x.empty_for = time::seconds(1);
    REQUIRE(x.run(run_through(x)));
    reached = x.turns > at;
    refused += x.nic.stats().no_memory;
    CHECK(x.nic.stats().no_memory <= 11u); // a wait after each: 1 s of 100 ms
    CHECK_EQ(x.nic.stats().register_errors, 0u);
    CHECK(x.nic.idle());
    REQUIRE(x.run(bed::detached(x))); // it waits for what run() has in flight
  }
  CHECK(at > 30);
  CHECK(refused > 10);
}

} // namespace
