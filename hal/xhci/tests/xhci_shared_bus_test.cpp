// Two hubs and a root port on one controller, under a usb::shared_bus: whatever one enumeration
// leaves behind, the next one's device is its own, wherever it is, and they may all be enumerated
// at once. Without the bus a hub's port that is left at address 0 is not known to the other
// hub's driver (xhci_next_port_test.cpp has the root ports, which the controller's driver knows).
#include "counted.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vtr/allocators/testing/refused_frames.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/usb/shared_bus.hpp>
#include <vtr/usb/testing/next_port.hpp>

using namespace xt;

namespace {

using usb::testing::breaking;
using usb::testing::named_device;
using shared = usb::shared_bus<driver>;
using bus_hub = usb::hub_device<shared, exec::executor, buffer_pool>;
constexpr unsigned third_port = second_port + 1;

// A started hub on each of the first two root ports; the third is free.
struct two_hubs : counted {
  static constexpr std::array<unsigned, 2> hub_ports{first_port, second_port};
  shared bus{drv};
  std::array<breaking<hub_model>, 2> hubs{breaking<hub_model>(std::uint8_t{4}),
                                          breaking<hub_model>(std::uint8_t{4})};
  std::array<usb::device, 2> on;
  std::array<bus_hub, 2> drivers{bus_hub(bus, ex, pool), bus_hub(bus, ex, pool)};

  two_hubs() {
    for (std::size_t i = 0; i < hubs.size(); ++i) {
      make_speed(hubs[i], usb::speed::high);
      dev.attach(hub_ports[i], &hubs[i]);
    }
    std::array<io::result<void>, 2> up{};
    REQUIRE(run([](two_hubs& x, std::array<io::result<void>, 2>& out) -> task<void> {
      co_await when_all(start(x, 0, out[0]), start(x, 1, out[1]));
    }(*this, up)));
    REQUIRE(up[0].has_value());
    REQUIRE(up[1].has_value());
  }
  static task<void> start(two_hubs& x, std::size_t which, io::result<void>& out) {
    lease scratch = x.buffer();
    auto root = x.drv.root_port(hub_ports[which]);
    out = co_await usb::enumerate_root(x.bus, root, x.ex, 0, scratch, x.on[which], {});
    if (out)
      out = co_await x.drivers[which].start(x.on[which], {});
  }

  // The places for a device: port 2 of either hub, and the third root port.
  enum class place : std::uint8_t { hub_a, hub_b, root };
  task<io::result<void>> enumerate_at(place where, lease& scratch, usb::device& into,
                                      io::cancel_token stop) {
    if (where != place::root)
      return drivers[static_cast<std::size_t>(where)].enumerate_port(2, 0, scratch, into, stop);
    return third(scratch, into, stop);
  }
  task<io::result<void>> third(lease& scratch, usb::device& into, io::cancel_token stop) {
    auto root = drv.root_port(third_port);
    co_return co_await usb::enumerate_root(bus, root, ex, 0, scratch, into, stop);
  }
  void plug_at(place where, named_device& f) {
    if (where == place::root)
      dev.attach(third_port, &f);
    else
      dev.plug(hubs[static_cast<std::size_t>(where)], 2, &f);
  }
  void unplug_at(place where) {
    if (where == place::root)
      dev.detach(third_port);
    else
      hubs[static_cast<std::size_t>(where)].unplug(2);
  }
  bool enabled_at(place where) {
    return where == place::root ? dev.port_enabled(third_port)
                                : hubs[static_cast<std::size_t>(where)].port_[2].enabled;
  }
};
using place = two_hubs::place;

// Two of the places, as next_port_contract asks for them.
template <place First, place Second>
struct pair_of : two_hubs {
  static constexpr std::array<place, 2> places{First, Second};
  task<io::result<void>> bring_up(int which, std::uint8_t, lease& scratch, usb::device& into,
                                  io::cancel_token stop) {
    return enumerate_at(places[which], scratch, into, stop);
  }
  void plug(int which, named_device& f) { plug_at(places[which], f); }
  void unplug(int which) { unplug_at(places[which]); }
  bool enabled(int which) { return enabled_at(places[which]); }
  auto& first_hub()
    requires(First != place::root)
  {
    return hubs[static_cast<std::size_t>(First)];
  }
};

template <place First, place Second>
std::string holds() {
  return usb::testing::next_port_contract<refused_frames::emptied_pool>(
      [] { return std::make_unique<pair_of<First, Second>>(); });
}

task<void> enumerate_into(two_hubs& x, place where, usb::device& into, io::result<void>& out) {
  lease scratch = x.buffer();
  out = co_await x.enumerate_at(where, scratch, into, {});
}

} // namespace

TEST_CASE("xhci shared bus: however an enumeration ends on a hub, another hub's is not mixed up") {
  CHECK_EQ((holds<place::hub_a, place::hub_b>()), std::string());
}

TEST_CASE("xhci shared bus: however an enumeration ends on a hub, a root port is not mixed up") {
  CHECK_EQ((holds<place::hub_a, place::root>()), std::string());
}

TEST_CASE("xhci shared bus: however an enumeration ends on a root port, a hub's is not mixed up") {
  CHECK_EQ((holds<place::root, place::hub_a>()), std::string());
}

TEST_CASE("xhci shared bus: two hubs and a root port are enumerated at once") {
  two_hubs x;
  constexpr std::array places{place::hub_a, place::hub_b, place::root};
  std::array<named_device, 3> devices{named_device(1), named_device(2), named_device(3)};
  for (std::size_t i = 0; i < places.size(); ++i) {
    x.plug_at(places[i], devices[i]);
    devices[i].other_at_zero = [&, i] {
      for (std::size_t other = 0; other < places.size(); ++other)
        if (other != i && x.enabled_at(places[other]) && devices[other].address == 0)
          return true;
      return false;
    };
  }
  std::array<usb::device, 3> found;
  std::array<io::result<void>, 3> ended{};
  REQUIRE(x.run([](two_hubs& at, std::array<usb::device, 3>& into,
                   std::array<io::result<void>, 3>& out) -> task<void> {
    co_await when_all(enumerate_into(at, place::hub_a, into[0], out[0]),
                      enumerate_into(at, place::hub_b, into[1], out[1]),
                      enumerate_into(at, place::root, into[2], out[2]));
  }(x, found, ended)));
  for (std::size_t i = 0; i < places.size(); ++i) {
    CHECK(ended[i].has_value());
    CHECK_EQ(found[i].descriptor.product, devices[i].number);
    CHECK_EQ(devices[i].collisions, 0u);
    CHECK(x.bus.in_use(found[i].address));
    CHECK(found[i].address != found[(i + 1) % places.size()].address);
  }
  CHECK(x.dev.violations.empty());
}
