// The ports of one hub whose driver shares its bus with nobody (usb_shared_bus_test has the
// others): what an enumeration that ends early leaves for the next port.
#include <array>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/hub_path.hpp>
#include <vtr/usb/testing/next_port.hpp>
#include <vtr/usb/testing/sim_host.hpp>

using namespace vtr;
using namespace vtr::usb;
using usb::testing::sim_host;

namespace {

using pool_type = fixed_buffer_pool<2048, 32>;

// Ports 2 and 3 of a started hub, for next_port_contract.
struct hub_ports {
  static constexpr std::array<std::uint8_t, 2> numbers{2, 3};
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  sim_host hc;
  int turns = 0; // of the last run()
  pool_type pool;
  usb::testing::breaking<usb::testing::hub_model> hub{std::uint8_t{4}};
  device on;
  hub_device<sim_host, exec::executor, pool_type> driver{hc, ex, pool};

  hub_ports() {
    hc.attach(&hub);
    io::result<void> up{};
    REQUIRE(run(start(*this, up)));
    REQUIRE(up.has_value());
  }
  ~hub_ports() { hc.shutdown(); }
  static task<void> start(hub_ports& x, io::result<void>& out) {
    const auto s = co_await reset_root_port(x.hc, x.ex, {});
    lease scratch = x.buffer();
    out = co_await enumerate(x.hc, x.ex, *s, 1, scratch, x.on, {});
    if (out)
      out = co_await x.driver.start(x.on, {});
  }

  // False if `t` does not end, or spins. `disturb` is called at turn `at`.
  bool run(task<void> t, int at = -1, const std::function<void()>& disturb = {}) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    const time::instant end = world.now() + time::seconds(200);
    for (turns = 0; !hook.done; ++turns) {
      if (turns == 200'000)
        return false;
      if (turns == at)
        disturb();
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(32) > 0;
      progress |= hc.poll();
      if (progress)
        continue;
      const time::instant next = ex.next_timer();
      if (next == time::instant::max() || next > end)
        return false;
      world.wait(next);
    }
    return true;
  }
  task<io::result<void>> bring_up(int which, std::uint8_t address, lease& scratch, device& into,
                                  io::cancel_token stop) {
    return driver.enumerate_port(numbers[which], address, scratch, into, stop);
  }
  void plug(int which, usb::testing::named_device& f) { hub.plug(numbers[which], &f); }
  void unplug(int which) { hub.unplug(numbers[which]); }
  bool enabled(int which) { return hub.port_[numbers[which]].enabled; }
  auto& first_hub() { return hub; }
  lease buffer() { return pool.try_acquire(); }
};

} // namespace

TEST_CASE("usb hub ports: however an enumeration ends, the hub's next port gives its own device") {
  CHECK_EQ(usb::testing::next_port_contract([] { return std::make_unique<hub_ports>(); }),
           std::string());
}

TEST_CASE("usb hub ports: a port whose reset is not known to be over is disabled once it must be") {
  hub_ports x;
  usb::testing::named_device fn(1);
  x.plug(0, fn);
  x.hub.how = usb::testing::breaks::lost_answer;
  x.hub.at = x.hub.seen + 2; // after the port's status and its change bit: the reset
  io::result<void> r{};
  time::instant ended{};
  const auto attempt = [](hub_ports& at, io::result<void>& out, time::instant& when) -> task<void> {
    lease scratch = at.buffer();
    device into;
    out = co_await at.bring_up(0, 5, scratch, into, {});
    when = at.world.now();
  };
  const time::instant begun = x.world.now();
  REQUIRE(x.run(attempt(x, r, ended)));
  CHECK(!r);
  CHECK_EQ(x.hub.resets, 1u);
  CHECK_EQ(x.hub.disables, 1u);
  CHECK(ended - begun >= hub_reset_longest);
}

TEST_CASE("usb hub ports: a device enumerated by its own steps is not turned off for the next") {
  hub_ports x;
  usb::testing::named_device first(1), second(2);
  x.plug(0, first);
  x.plug(1, second);
  io::result<void> r{};
  const auto both = [](hub_ports& at, io::result<void>& out) -> task<void> {
    lease scratch = at.buffer();
    device into;
    const auto s = co_await at.driver.reset_port(hub_ports::numbers[0], {});
    out = co_await enumerate(at.hc, at.ex, *s, 5, scratch, into, {});
    if (out)
      out = co_await at.bring_up(1, 6, scratch, into, {});
  };
  REQUIRE(x.run(both(x, r)));
  CHECK(r.has_value());
  CHECK(x.enabled(0));
  CHECK_EQ(first.address, 5);
  CHECK_EQ(second.address, 6);
}
