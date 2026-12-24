// One device at address 0: a request to that address reaches the device on the port that was
// reset last, or fails. However an enumeration ends, the next port's gives its own device
// (vtr/usb/testing/next_port.hpp), for root ports, for a hub's ports, and from one to the
// other; and what a port reset that is overtaken, refused or out of reach leaves behind.
#include "fixture.hpp"

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vtr/allocators/testing/refused_frames.hpp>
#include <vtr/usb/testing/next_port.hpp>

using namespace xt;

namespace {

using usb::testing::breaking;
using usb::testing::named_device;
using hub_dev = usb::hub_device<driver, exec::executor, buffer_pool>;
constexpr unsigned first_port = usb2_port, second_port = usb2_port + 1;

// The fixture with run() as next_port_contract asks for it.
struct counted : fixture {
  int turns = 0;
  bool run(task<void> t, int at = -1, const std::function<void()>& disturb = {}) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    for (turns = 0; !hook.done; ++turns) {
      if (turns == 100'000)
        return false;
      if (turns == at)
        disturb();
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(64) > 0;
      progress |= dev.step();
      progress |= drv.poll();
      if (progress)
        continue;
      const time::instant next = ex.next_timer();
      if (next == time::instant::max())
        return false;
      w.wait(next);
    }
    return true;
  }
  lease buffer() { return pool.try_acquire(); }
  // Resets root port `port` and enumerates its device.
  task<io::result<void>> at_root(unsigned port, std::uint8_t address, lease& scratch,
                                 usb::device& into, io::cancel_token stop) {
    auto at = drv.root_port(port);
    const auto s = co_await usb::reset_root_port(at, ex, stop);
    if (!s)
      co_return std::unexpected(s.error());
    co_return co_await usb::enumerate(drv, ex, *s, address, scratch, into, stop);
  }
};

// Two root ports.
struct root_ports : counted {
  static constexpr std::array<unsigned, 2> numbers{first_port, second_port};
  task<io::result<void>> bring_up(int which, std::uint8_t address, lease& scratch,
                                  usb::device& into, io::cancel_token stop) {
    return at_root(numbers[which], address, scratch, into, stop);
  }
  void plug(int which, named_device& f) { dev.attach(numbers[which], &f); }
  void unplug(int which) { dev.detach(numbers[which]); }
  bool enabled(int which) { return dev.port_enabled(numbers[which]); }
};

// Two USB 3 root ports. Each is a link of its own, on as soon as a device is plugged in: two
// devices can be at address 0, and the driver tells them apart by their ports.
struct usb3_ports : counted {
  static constexpr bool own_links = true;
  static constexpr std::array<unsigned, 2> numbers{usb3_port, usb3_port + 1};
  task<io::result<void>> bring_up(int which, std::uint8_t address, lease& scratch,
                                  usb::device& into, io::cancel_token stop) {
    return at_root(numbers[which], address, scratch, into, stop);
  }
  void plug(int which, named_device& f) {
    make_speed(f, usb::speed::super);
    dev.attach(numbers[which], &f);
  }
  void unplug(int which) { dev.detach(numbers[which]); }
  bool enabled(int which) { return dev.port_enabled(numbers[which]); }
};

// A started hub on the first root port.
struct with_hub : counted {
  breaking<hub_model> hub{std::uint8_t{4}};
  usb::device on;
  hub_dev hub_driver{drv, ex, pool};

  with_hub() {
    make_speed(hub, usb::speed::high);
    dev.attach(first_port, &hub);
    io::result<void> up{};
    REQUIRE(run(start(*this, up)));
    REQUIRE(up.has_value());
  }
  static task<void> start(with_hub& x, io::result<void>& out) {
    lease scratch = x.buffer();
    out = co_await x.at_root(first_port, 1, scratch, x.on, {});
    if (out)
      out = co_await x.hub_driver.start(x.on, {});
  }
};

// Ports 2 and 3 of the hub.
struct hub_ports : with_hub {
  static constexpr std::array<std::uint8_t, 2> numbers{2, 3};
  task<io::result<void>> bring_up(int which, std::uint8_t address, lease& scratch,
                                  usb::device& into, io::cancel_token stop) {
    return hub_driver.enumerate_port(numbers[which], address, scratch, into, stop);
  }
  void plug(int which, named_device& f) { dev.plug(hub, numbers[which], &f); }
  void unplug(int which) { hub.unplug(numbers[which]); }
  bool enabled(int which) { return hub.port_[numbers[which]].enabled; }
  auto& first_hub() { return hub; }
};

// Port 2 of the hub and the root port beside it: `HubFirst` says which is enumerated first.
template <bool HubFirst>
struct hub_and_root : with_hub {
  static constexpr int on_hub = HubFirst ? 0 : 1;
  task<io::result<void>> bring_up(int which, std::uint8_t address, lease& scratch,
                                  usb::device& into, io::cancel_token stop) {
    return which == on_hub ? hub_driver.enumerate_port(2, address, scratch, into, stop)
                           : at_root(second_port, address, scratch, into, stop);
  }
  void plug(int which, named_device& f) {
    if (which == on_hub)
      dev.plug(hub, 2, &f);
    else
      dev.attach(second_port, &f);
  }
  void unplug(int which) {
    if (which == on_hub)
      hub.unplug(2);
    else
      dev.detach(second_port);
  }
  bool enabled(int which) {
    return which == on_hub ? hub.port_[2].enabled : dev.port_enabled(second_port);
  }
  auto& first_hub()
    requires HubFirst
  {
    return hub;
  }
};

template <class Bed>
std::string holds(bool leaves_one = false) {
  return usb::testing::next_port_contract<refused_frames::emptied_pool>(
      [] { return std::make_unique<Bed>(); }, leaves_one);
}

// A transfer whose end a test looks at: an enumeration's first read, or a hub's port reset.
struct watched : usb::transfer {
  explicit watched(usb::pipe on) : pipe(on) {
    p = &pipe;
    on_complete = [](usb::transfer& t) noexcept { static_cast<watched&>(t).done = true; };
  }
  bool refused() const { return done && !status && status.error() == io::error::not_connected; }
  usb::pipe pipe;
  bool done = false;
};
std::unique_ptr<watched> first_read(fixture& f) {
  auto read = std::make_unique<watched>(usb::control_pipe(0, 8, usb::speed::full));
  read->setup = usb::get_descriptor(usb::descriptor::device, 0, 8);
  read->buffer = f.pool.try_acquire();
  f.drv.submit(*read);
  f.spin(20);
  return read;
}

} // namespace

TEST_CASE("xhci: however an enumeration ends, the next root port gives its own device") {
  CHECK_EQ(holds<root_ports>(), std::string());
}

TEST_CASE("xhci: however an enumeration ends, the next USB 3 port gives its own device") {
  CHECK_EQ(holds<usb3_ports>(), std::string());
}

TEST_CASE("xhci: what is sent to a device that was exchanged for another ends in not_connected") {
  for (const usb::speed at : {usb::speed::super, usb::speed::high})
    for (const bool seen : {true, false}) { // whether the driver has looked at the port since
      pipes f(at);
      ecm_model next(ecm_at(at));
      make_speed(next, at);
      f.dev.detach(f.port);
      f.dev.attach(f.port, &next);
      if (seen)
        f.spin();
      const auto written = f.transfer(f.out, f.data(100));
      REQUIRE(!written.status);
      CHECK_EQ(written.status.error(), io::error::not_connected);
      const auto asked = request(f, f.d.ep0, usb::set_configuration(2), {});
      REQUIRE(!asked.status);
      CHECK_EQ(asked.status.error(), io::error::not_connected);
      CHECK(f.fn.from_host.empty());
      CHECK(next.from_host.empty());
      CHECK_EQ(next.configuration, 0);

      f.connect(); // the port gives the new one, at the old one's address
      REQUIRE(f.transfer(f.out, f.data(100)).status.has_value());
      CHECK_EQ(next.from_host.size(), 1u);
      CHECK(f.fn.from_host.empty());
    }
}

TEST_CASE("xhci: a device whose port the controller turned off is gone, though still plugged in") {
  pipes f;
  f.dev.disable_port(f.port); // PEC without CSC, as after a port error
  f.spin();
  const auto written = f.transfer(f.out, f.data(100));
  REQUIRE(!written.status);
  CHECK_EQ(written.status.error(), io::error::not_connected);
  f.connect();
  f.still_works();
}

TEST_CASE("xhci: however an enumeration ends, the hub's next port gives its own device") {
  CHECK_EQ(holds<hub_ports>(), std::string());
}

TEST_CASE("xhci: however an enumeration ends behind a hub, the next root port is not mixed up") {
  CHECK_EQ(holds<hub_and_root<true>>(true), std::string());
}

TEST_CASE("xhci: however an enumeration ends on a root port, the hub's next is not mixed up") {
  CHECK_EQ(holds<hub_and_root<false>>(), std::string());
}

// What the controller or the memory refuses the first device's slot.
enum class refusal : std::uint8_t { pages, slot, default_state };

TEST_CASE("xhci: a device that is refused its slot is not taken for the next port's") {
  for (const refusal what : {refusal::pages, refusal::slot, refusal::default_state}) {
    root_ports f;
    usb::testing::detail::next_port_case<root_ports> x(f);
    if (what == refusal::pages)
      f.pages.fail_after = 0;
    else if (what == refusal::slot)
      f.dev.fail_next[xhci::trb_type::enable_slot] = xhci::cc::no_slots;
    else
      f.dev.fail_next[xhci::trb_type::address_device] = xhci::cc::transaction;
    CHECK(!x.first(-1, {}, {}));
    CHECK_EQ(x.devices[0].seen, 0u);
    f.pages.recover();
    x.reaches_both(true);
    CHECK_EQ(x.collisions(), 0u);
    CHECK_EQ(x.failed, std::string());
  }
}

TEST_CASE("xhci: a root port whose reset ends after another port's was begun is disabled") {
  root_ports f;
  named_device first(1), second(2);
  f.plug(0, first);
  f.plug(1, second);
  f.spin();
  f.drv.root_port(first_port).set_port_reset(true);
  f.drv.root_port(second_port).set_port_reset(true);
  f.spin();
  CHECK(!f.dev.port_enabled(first_port));
  CHECK(f.dev.port_enabled(second_port));
  CHECK(first_read(f)->status.has_value());
  CHECK_EQ(first.seen, 0u);
  CHECK_EQ(second.seen, 1u);
}

TEST_CASE("xhci: a USB 3 port keeps its device while another port is enumerated") {
  root_ports f;
  named_device first(1), second(2);
  make_speed(first, usb::speed::super);
  f.dev.attach(usb3_port, &first);
  f.plug(1, second);
  f.spin();
  f.drv.root_port(usb3_port).set_port_reset(true);
  f.spin();
  f.drv.root_port(second_port).set_port_reset(true);
  f.spin();
  CHECK(f.dev.port_enabled(usb3_port)); // written as disabled, its link would stay down
}

TEST_CASE("xhci: a hub's port reset that fails leaves no other device at address 0") {
  for (const bool has_slot : {true, false}) { // the root port's device, which has no address
    with_hub f;
    named_device beside(1);
    f.dev.attach(second_port, &beside);
    f.spin();
    f.drv.root_port(second_port).set_port_reset(true);
    f.spin();
    if (has_slot)
      REQUIRE(first_read(f)->status.has_value());
    watched reset(f.on.ep0);
    reset.setup = usb::set_port_feature(2, usb::hub_feature::port_reset);
    f.hub.at = f.hub.seen;
    f.hub.how = usb::testing::breaks::lost_answer;
    f.drv.submit(reset);
    f.spin();
    REQUIRE(reset.done);
    CHECK(!reset.status);
    const unsigned commands = f.dev.commands;
    CHECK(first_read(f)->refused());
    CHECK_EQ(f.dev.commands, commands); // no slot is asked for
    CHECK_EQ(beside.seen, has_slot ? 1u : 0u);
    CHECK(!f.dev.port_enabled(second_port));
  }
}

TEST_CASE("xhci: a port reset again as its device gets its address is still left at address 0") {
  root_ports f;
  named_device first(1), second(2);
  f.plug(0, first);
  f.plug(1, second);
  f.spin();
  f.drv.root_port(first_port).set_port_reset(true);
  f.spin();
  REQUIRE(first_read(f)->status.has_value());
  watched address(usb::control_pipe(0, 64, usb::speed::full));
  address.setup = usb::set_address(5);
  f.drv.submit(address);
  f.drv.poll(); // the controller has done it; the driver has not read so
  CHECK_EQ(first.address != 0, true);
  f.drv.root_port(first_port).set_port_reset(true);
  f.spin();
  CHECK_EQ(first.address, 0);
  CHECK(f.dev.port_enabled(first_port)); // it is the port reset last
  f.drv.root_port(second_port).set_port_reset(true);
  f.spin();
  CHECK(!f.dev.port_enabled(first_port));
}

TEST_CASE("xhci: a port six hubs deep, out of reach, is not another port's device") {
  counted bed;
  std::array<hub_model, 6> hubs{hub_model(2), hub_model(2), hub_model(2),
                                hub_model(2), hub_model(2), hub_model(2)};
  std::array<usb::device, 6> found;
  std::array<std::unique_ptr<hub_dev>, 6> drivers;
  named_device beside(1);
  bed.dev.attach(second_port, &beside);
  bed.dev.attach(first_port, hubs.data());
  for (std::size_t i = 0; i + 1 < hubs.size(); ++i)
    bed.dev.plug(hubs[i], 1, &hubs[i + 1]);
  const auto climb = [](counted& at, auto& all, auto& devices, bool& out_ok) -> task<void> {
    lease scratch = at.buffer();
    auto up = co_await at.at_root(first_port, 1, scratch, devices[0], {});
    for (std::size_t i = 0; up && i < all.size(); ++i) {
      all[i] = std::make_unique<hub_dev>(at.drv, at.ex, at.pool);
      up = co_await all[i]->start(devices[i], {});
      if (up && i + 1 < all.size())
        up = co_await all[i]->enumerate_port(1, static_cast<std::uint8_t>(i + 2), scratch,
                                             devices[i + 1], {});
    }
    out_ok = up.has_value();
  };
  bool ok = false;
  REQUIRE(bed.run(climb(bed, drivers, found, ok)));
  REQUIRE(ok);
  bed.drv.root_port(second_port).set_port_reset(true);
  bed.spin();
  REQUIRE(first_read(bed)->status.has_value());
  REQUIRE(request(bed, found[5].ep0, usb::set_port_feature(1, usb::hub_feature::port_reset), {})
              .status.has_value());
  CHECK_EQ(bed.drv.stats().no_route, 1u);
  CHECK(first_read(bed)->refused());
  CHECK_EQ(beside.seen, 1u);
}
