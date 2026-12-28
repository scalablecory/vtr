// However the enumeration of a device behind a hub ends, the next port's gives its own device
// (vtr/usb/testing/next_port.hpp). The controller has one root port, whose reset resets every
// device, so only a hub's ports can leave two devices at address 0: a high-speed hub with
// full-speed devices, reached in splits by the port that was reset last, and with high-speed
// ones, which nothing but their address tells apart.
#include <algorithm>
#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vtr/allocators/testing/refused_frames.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/dwc2/splits.hpp>
#include <vtr/dwc2/testing/sim_dwc2.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/hub.hpp>
#include <vtr/usb/testing/next_port.hpp>

using namespace vtr;
using dwc2::testing::host_dma;
using dwc2::testing::sim_dwc2;

namespace {

using driver = dwc2::host<dwc2::splits<sim_dwc2::space::bus_type>, host_dma>;
using hub_driver = usb::hub_device<driver, exec::executor, buffer_pool>;

// Ports 2 and 3 of a started high-speed hub, with devices of speed `Speed`.
template <usb::speed Speed>
struct hub_ports {
  static constexpr std::array<std::uint8_t, 2> numbers{2, 3};
  host_dma dma;
  sim_dwc2 dev{dma};
  usb::testing::breaking<usb::testing::hub_model> hub{std::uint8_t{4}};
  driver drv;
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  fixed_buffer_pool<2048, 16> pool;
  usb::device on;
  hub_driver ports{drv, ex, pool};
  int turns = 0;

  hub_ports() {
    hub.speed = usb::speed::high;
    hub.device_descriptor[6] = std::byte{1}; // bDeviceProtocol: one TT (11.23.1)
    dev.attach(&hub);
    REQUIRE(drv.init(dev.bus(), dma).has_value());
    io::result<void> up = std::unexpected(io::error::closed);
    REQUIRE(run(start(*this, up)));
    REQUIRE(up.has_value());
  }
  ~hub_ports() {
    drv.shutdown();
    CHECK_EQ(dev.violations.empty() ? std::string() : dev.violations.front(), std::string());
    CHECK_EQ(dev.s.faults(), 0u);
    CHECK_EQ(dma.live, 0);
  }
  static task<void> start(hub_ports& x, io::result<void>& out) {
    const auto s = co_await usb::reset_root_port(x.drv, x.ex, {});
    if (!s) {
      out = std::unexpected(s.error());
      co_return;
    }
    lease scratch = x.buffer();
    out = co_await usb::enumerate(x.drv, x.ex, *s, 1, scratch, x.on, {});
    if (out)
      out = co_await x.ports.start(x.on, {});
  }

  // One turn is a microframe, or up to a millisecond when nothing moved in the last: a wait of
  // tens of milliseconds has no state that a turn for each microframe of it would show.
  bool run(task<void> t, int at = -1, const std::function<void()>& disturb = {}) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    bool moved = true;
    const time::instant limit = world.now() + time::seconds(50);
    for (turns = 0; !hook.done && world.now() < limit; ++turns) {
      if (turns == at)
        disturb();
      const time::instant next = world.now() + time::microseconds(125);
      world.wait(moved ? next : std::clamp(ex.next_timer(), next, next + time::microseconds(875)));
      moved = dev.step();
      moved |= drv.poll();
      moved |= ex.fire_timers() > 0;
      while (ex.run_ready(64) > 0)
        moved = true;
    }
    return hook.done;
  }
  task<io::result<void>> bring_up(int which, std::uint8_t address, lease& scratch,
                                  usb::device& into, io::cancel_token stop) {
    return ports.enumerate_port(numbers[which], address, scratch, into, stop);
  }
  void plug(int which, usb::testing::named_device& f) {
    f.speed = Speed;
    hub.plug(numbers[which], &f);
  }
  void unplug(int which) { hub.unplug(numbers[which]); }
  bool enabled(int which) { return hub.port_[numbers[which]].enabled; }
  auto& first_hub() { return hub; }
  lease buffer() { return pool.try_acquire(); }
};

template <usb::speed Speed>
std::string holds() {
  return usb::testing::next_port_contract<refused_frames::emptied_pool>(
      [] { return std::make_unique<hub_ports<Speed>>(); });
}

} // namespace

TEST_CASE("dwc2: however an enumeration ends in splits, the next port gives its own device") {
  CHECK_EQ(holds<usb::speed::full>(), std::string());
}

TEST_CASE("dwc2: however a high-speed device's enumeration ends, the next port gives its own") {
  CHECK_EQ(holds<usb::speed::high>(), std::string());
}
