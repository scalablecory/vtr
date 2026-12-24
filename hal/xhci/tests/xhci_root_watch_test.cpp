// usb::root_watcher over the xHCI model: the contract (vtr/usb/testing/root_watch.hpp) with one
// run() and with two, and what only a controller with USB 3 ports and several hubs shows.
#include "fixture.hpp"

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <vtr/allocators/testing/refused_frames.hpp>
#include <vtr/usb/root_watch.hpp>
#include <vtr/usb/testing/root_watch.hpp>

using namespace xt;

namespace {

using usb::testing::slow_device;
using usb::testing::detail::told_event;

// Three USB 2 ports of the fixture.
struct bed : fixture {
  static constexpr std::array<unsigned, 3> numbers{usb2_port, usb2_port + 1, usb2_port + 2};
  sim::world& world = w;
  driver& controller() { return drv; }
  void plug(int which, usb::testing::standard_function& f) { dev.attach(numbers[which], &f); }
  void unplug(int which) { dev.detach(numbers[which]); }
  bool enabled(int which) { return dev.port_enabled(numbers[which]); }
  bool poll() {
    const bool moved = dev.step();
    return drv.poll() || moved;
  }
  void halt() { drv.shutdown(); }
  lease buffer() { return pool.try_acquire(); }
};
using watch_case = usb::testing::detail::watch_case<bed>;
static_assert(sizeof(watch_case::watcher_type) <= 640);

std::string holds(int runs) {
  return usb::testing::root_watch_contract<refused_frames::emptied_pool>(
      [] { return std::make_unique<bed>(); }, runs);
}

} // namespace

TEST_CASE("xhci root watch: the contract, with one run") { CHECK_EQ(holds(1), std::string()); }

TEST_CASE("xhci root watch: the contract, with two runs") { CHECK_EQ(holds(2), std::string()); }

TEST_CASE("xhci root watch: a USB 3 device exchanged between two looks is noticed") {
  bed b;
  watch_case x(b);
  for (auto& f : x.devices)
    make_speed(f, usb::speed::super);
  x.start();
  b.dev.attach(usb3_port, &x.devices[0]);
  x.go(500);
  REQUIRE(x.events.size() == 1);
  CHECK_EQ(x.events[0].product, x.devices[0].number);
  b.dev.detach(usb3_port);
  b.dev.attach(usb3_port, &x.devices[1]);
  x.go(500);
  REQUIRE(x.events.size() == 4); // gone, let go, the other
  CHECK(x.events[1].what == told_event::disconnected);
  CHECK(x.events[3].what == told_event::connected);
  CHECK_EQ(x.events[3].product, x.devices[1].number);
  CHECK_EQ(x.failed, std::string());
}

TEST_CASE("xhci root watch: a stick that moves from the USB 2 to the USB 3 port") {
  for (const int stays : {50, 140, 500}) {
    bed b;
    watch_case x(b);
    x.start();
    b.dev.attach(usb2_port, &x.devices[0]);
    x.go(stays);
    b.dev.detach(usb2_port);
    make_speed(x.devices[0], usb::speed::super);
    b.dev.attach(usb3_port, &x.devices[0]);
    x.go(800);
    // Told at the first port only if it was there long enough.
    REQUIRE(x.events.size() == (stays == 500 ? 4u : 1u));
    CHECK(x.events.back().what == told_event::connected);
    CHECK_EQ(unsigned{x.events.back().port}, usb3_port);
    CHECK_EQ(x.failed, std::string());
  }
}

namespace {

// A sink that drives a hub on the watcher's bus.
struct hub_sink {
  using shared = usb::shared_bus<driver>;
  using hub_type = usb::hub_device<shared, exec::executor, buffer_pool>;
  explicit hub_sink(bed& b) : on(&b) {}
  bed* on;
  std::optional<hub_type> hub{};
  usb::device hub_at, behind;
  io::result<void> started = std::unexpected(io::error::closed);
  unsigned connects = 0;

  void connected(usb::place, const usb::device& found, std::span<const std::byte>) {
    ++connects;
    if (found.descriptor.device_class != 9)
      return;
    hub_at = found;
    start_detached(bring_up());
  }
  task<void> disconnected(usb::place) { co_return; }
  void failed(usb::place, io::error) {}
  task<void> bring_up() {
    started = co_await hub->start(hub_at, {});
    if (!started)
      co_return;
    lease scratch = on->buffer();
    started = co_await hub->enumerate_port(2, 0, scratch, behind, {});
  }
};

} // namespace

TEST_CASE("xhci root watch: a second try past address 0 goes on beside another run's try") {
  // Which run() looks first after the plug depends on the moment. When it is the one without a
  // device, the other's try is in nobody's way.
  std::uint32_t least = 9;
  for (int at = 0; at < 100; at += 10) {
    bed b;
    watch_case x(b);
    x.devices[0].slow_at = 2; // after its address
    x.devices[0].needs = time::milliseconds(3000);
    x.start(2);
    x.plug(0);
    x.go(2500 + at); // in the second try
    REQUIRE(x.watcher.stats().tries == 2);
    x.plug(1);
    x.go(9000);
    x.expect_up(0, "the slow device is connected");
    x.expect_up(1, "and the other");
    CHECK_EQ(x.failed, std::string());
    least = std::min(least, x.watcher.stats().gave_way);
  }
  CHECK_EQ(least, 0u);
}

TEST_CASE("xhci root watch: a hub on its bus takes turns with the root ports") {
  bed b;
  hub_sink sink(b);
  usb::root_watcher ports(b.drv, b.ex, sink);
  sink.hub.emplace(ports.bus(), b.ex, b.pool);
  hub_model model(4);
  make_speed(model, usb::speed::high);
  slow_device behind(1), beside(2);
  b.dev.attach(bed::numbers[0], &model);
  b.dev.plug(model, 2, &behind);
  behind.other_at_zero = [&] { return beside.seen != 0 && beside.address == 0; };
  beside.other_at_zero = [&] {
    return behind.seen != 0 && model.port_[2].enabled && behind.address == 0;
  };
  io::cancel_source stop;
  lease scratch = b.buffer();
  start_detached(ports.run(scratch, stop.token()));
  const auto go = [&](int ms) {
    for (int i = 0; i < ms * 4; ++i) {
      while (b.ex.fire_timers() + b.ex.run_ready(64) > 0 || b.poll()) {
      }
      b.w.wait(b.w.now() + time::microseconds(250));
    }
  };
  go(200);
  b.dev.attach(bed::numbers[1], &beside);
  go(1000);
  REQUIRE(sink.started.has_value());
  CHECK_EQ(sink.connects, 2u);
  CHECK_EQ(sink.behind.descriptor.product, behind.number);
  CHECK_EQ(behind.collisions + beside.collisions, 0u);
  CHECK(sink.behind.address != sink.hub_at.address);
  stop.request_cancel();
  go(10);
  sink.hub.reset();
}
