// A hub that leaves the bus while a device behind it is being enumerated: between its
// port's reset and the first transfer to address 0, the driver knows the device to come
// only by the hub's record, which goes with the hub.
#include "fixture.hpp"

#include <memory>
#include <vtr/testing/panics.hpp>

using namespace xt;

namespace {

using hub_dev = usb::hub_device<driver, exec::executor>;
task<void> start_hub(fixture& f, hub_dev& hub, usb::device& d, io::result<void>& out) {
  out = co_await hub.start(d, f.pool.try_acquire(), {});
}

// A transfer whose end a test looks at.
struct watched : usb::transfer {
  explicit watched(usb::pipe on) : pipe(on) {
    p = &pipe;
    on_complete = [](usb::transfer& t) noexcept { static_cast<watched&>(t).done = true; };
  }
  usb::pipe pipe;
  bool done = false;
};

// A high-speed device on a USB 2 port, and a started hub on the port before it.
struct hub_and_neighbor : fixture {
  hub_and_neighbor() : neighbor(ecm_at(usb::speed::high)), hub(4), hub_driver(drv, ex) {
    make_speed(neighbor, usb::speed::high);
    make_speed(hub, usb::speed::high);
  }
  // `hub_first`: the hub takes the first record, else the neighbor does.
  bool start(bool hub_first) {
    const auto add_hub = [&] {
      dev.attach(usb2_port, &hub);
      io::result<void> started = std::unexpected(io::error::closed);
      return enumerate_on(*this, usb2_port, 2, hub_device) &&
             run(start_hub(*this, hub_driver, hub_device, started)) && started;
    };
    const auto add_neighbor = [&] {
      dev.attach(usb2_port + 1, &neighbor);
      return enumerate_on(*this, usb2_port + 1, 1, neighbor_device).has_value();
    };
    return hub_first ? add_hub() && add_neighbor() : add_neighbor() && add_hub();
  }
  // The first transfer of an enumeration, as usb::enumerate sends it.
  std::unique_ptr<watched> first_read() {
    usb::pipe zero = hub_device.ep0;
    zero.address = 0;
    auto read = std::make_unique<watched>(zero);
    read->setup = usb::get_descriptor(usb::descriptor::device, 0, 8);
    read->buffer = pool.try_acquire();
    drv.submit(*read);
    return read;
  }
  bool reset_port_2() {
    return request(*this, hub_device.ep0, usb::set_port_feature(2, usb::hub_feature::port_reset),
                   {})
        .status.has_value();
  }

  ecm_model neighbor;
  hub_model hub;
  usb::device neighbor_device, hub_device;
  hub_dev hub_driver;
};

bool refused(const watched& t) {
  return t.done && !t.status && t.status.error() == io::error::not_connected;
}

// The hub and its neighbor leave before the first transfer. True when the driver lives
// through the next port reset, which looks at every record's parent.
bool lives_when_both_leave() {
  hub_and_neighbor f;
  if (!f.start(false) || !f.reset_port_2())
    return false;
  f.dev.detach(usb2_port);
  f.dev.detach(usb2_port + 1);
  f.spin(20);
  if (f.drv.stats().slots_disabled != 2)
    return false;
  f.dev.hang_commands = true; // the device's record stays while its slot is asked for
  const auto read = f.first_read();
  f.drv.poll();
  f.drv.root_port(usb2_port + 2).set_port_reset(true);
  f.dev.release_commands();
  f.spin(20);
  return refused(*read);
}

} // namespace

TEST_CASE("xhci: a hub that leaves after its port's reset leaves no path to its record") {
  CHECK(testing::holds_in_child(lives_when_both_leave));
}

TEST_CASE("xhci: a device that takes a lost hub's record is not taken for the hub") {
  hub_and_neighbor f;
  REQUIRE(f.start(true));
  REQUIRE(f.reset_port_2());
  // The neighbor stays: only the hub's record is free, and the next device takes it.
  f.dev.detach(usb2_port);
  f.spin(20);
  REQUIRE(f.drv.stats().slots_disabled == 1u);
  const unsigned commands = f.dev.commands;
  const auto read = f.first_read();
  f.spin(20);
  CHECK(refused(*read));
  CHECK_EQ(f.dev.commands, commands); // no slot is asked for: it would be its own parent
}

TEST_CASE("xhci: a port's reset that ends after its hub has left expects no device") {
  hub_and_neighbor f;
  REQUIRE(f.start(true));
  watched reset(f.hub_device.ep0);
  reset.setup = usb::set_port_feature(2, usb::hub_feature::port_reset);
  f.drv.submit(reset);
  f.drv.poll(); // on its ring
  // The driver reads the port's event first, and with it that the hub has left.
  f.dev.inject({std::uint64_t{usb2_port} << 24, std::uint32_t{xhci::cc::success} << 24,
                xhci::ctl::type(xhci::trb_type::port_status_change)});
  for (int i = 0; i < 5; ++i)
    f.dev.step();
  f.dev.detach(usb2_port);
  f.dev.hang_commands = true; // the hub's record stays
  const auto read = f.first_read();
  f.drv.poll();
  f.drv.poll();
  CHECK(refused(*read));
  f.dev.release_commands();
  f.spin(20);
  CHECK(reset.done);
  CHECK_EQ(f.dev.slots_in_use(), 1u);
}
