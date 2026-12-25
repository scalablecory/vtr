// usb::sockets and usb::stick over the xHCI model: the contract (vtr/usb/testing/sockets.hpp), and
// a hub of USB 3, whose halves are two devices at two ports.
#include "fixture.hpp"

#include <array>
#include <memory>
#include <string>
#include <vtr/allocators/testing/refused_frames.hpp>
#include <vtr/usb/sockets.hpp>
#include <vtr/usb/testing/sockets.hpp>

using namespace xt;

namespace {

using usb::testing::detail::socket_event;

// The first USB 2 port of the fixture.
struct bed : fixture {
  static constexpr std::array<unsigned, 1> numbers{usb2_port};
  sim::world& world = w;
  driver& controller() { return drv; }
  void plug(int which, usb::testing::standard_function& f) { dev.attach(numbers[which], &f); }
  void plug(int which, hub_model& hub) { dev.attach(numbers[which], &hub); }
  void plug_on(hub_model& hub, std::uint8_t port, auto& device) { dev.plug(hub, port, &device); }
  void unplug(int which) { dev.detach(numbers[which]); }
  bool poll() {
    const bool moved = dev.step();
    return drv.poll() || moved;
  }
  void halt() { drv.shutdown(); }
  lease buffer() { return pool.try_acquire(); }
};
using socket_case = usb::testing::detail::socket_case<bed>;

} // namespace

TEST_CASE("xhci sockets: the contract") {
  CHECK_EQ(usb::testing::sockets_contract<refused_frames::emptied_pool>(
               [] { return std::make_unique<bed>(); }),
           std::string());
}

TEST_CASE("xhci sockets: a USB 3 hub's half of USB 2 works, and the other is unsupported") {
  bed b;
  socket_case x(b);
  hub_model fast(4);
  make_speed(fast, usb::speed::super);
  make_speed(x.hub, usb::speed::high);
  x.put(x.hub, 2, &x.nets[0]);
  x.start();
  b.dev.attach(usb3_port, &fast);
  b.plug(0, x.hub);
  x.go(3000);
  const usb::socket other{{usb3_port}};
  CHECK_EQ(x.count(socket_event::came, other), 1u);
  REQUIRE(x.is(other, socket_event::failed));
  CHECK(x.last(other)->why == io::error::unsupported);
  CHECK(x.is(x.in(2), socket_event::came));
  CHECK_EQ(x.usb.hubs(), 1u);
  b.dev.detach(usb3_port);
  x.go(500);
  CHECK(x.is(other, socket_event::left));
  CHECK_EQ(x.failed, std::string());
}
