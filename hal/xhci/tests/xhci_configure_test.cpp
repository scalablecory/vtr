// Endpoints that a Configure Endpoint command drops, keeps or fails to change, while
// transfers come and end around it. An endpoint the controller still has must keep its
// ring: its context names it.
#include "fixture.hpp"

#include <memory>
#include <vector>

using namespace xt;

namespace {

constexpr unsigned notify_dci = 3; // the ECM's interrupt IN 1, there before SET_CONFIGURATION
constexpr std::uint8_t configure = xhci::trb_type::configure_endpoint;

// A device whose notification endpoint is read, beside its data endpoints.
struct notified : pipes {
  struct read : usb::transfer {
    usb::pipe pipe{};
    bool done = false;
  };
  read& start_read(unsigned endpoint = 1) {
    auto& r = *reads.emplace_back(std::make_unique<read>());
    r.pipe = d.ep0;
    r.pipe.busy = false; // (ep0's, while a request is on it)
    r.pipe.endpoint = static_cast<std::uint8_t>(endpoint);
    r.pipe.dir = usb::direction::in;
    r.pipe.type = usb::transfer_type::interrupt;
    r.pipe.max_packet = 64;
    r.pipe.interval = 4;
    r.p = &r.pipe;
    r.buffer = pool.try_acquire();
    r.on_complete = [](usb::transfer& t) noexcept { static_cast<read&>(t).done = true; };
    drv.submit(r);
    spin(10);
    return r;
  }
  // The device has something to say: the read that waits ends, with it.
  bool notify(read& r) {
    fn.notifications.push_back(usb::testing::bytes(8, std::byte{1}));
    spin(10);
    return r.done && r.status && *r.status == 8;
  }
  bool notified_once() { return notify(start_read()); }
  // The same once the device's toggle is at DATA0 again: a read that ended after the
  // SET_CONFIGURATION it waited through has moved it on.
  bool notified_after_clear() {
    REQUIRE(request(*this, d.ep0, usb::clear_halt(0x81), {}).status.has_value());
    return notified_once();
  }
  // SET_CONFIGURATION succeeds; the command that drops the idle endpoints is issued, and
  // waits when the model's commands hang.
  void configure_again() {
    start_detached(control_task(drv, ex, d.ep0, usb::set_configuration(2), lease{}, set));
    spin(10);
  }
  std::uint64_t ring_of(unsigned dci) const {
    return dev.dequeue(slot, dci) / (sizeof(xhci::trb) * xhci::ring_trbs);
  }
  // True when three endpoints that come new get rings that are not the one of `dci`.
  bool others_get_other_rings(unsigned dci) {
    REQUIRE(dev.endpoint_enabled(slot, dci));
    const std::uint64_t ring = ring_of(dci);
    bool other = true;
    for (unsigned endpoint = 5; endpoint <= 7; ++endpoint) {
      start_read(endpoint);
      REQUIRE(dev.endpoint_enabled(slot, 2 * endpoint + 1));
      other &= ring_of(2 * endpoint + 1) != ring;
    }
    return other;
  }
  ~notified() { drv.shutdown(); } // the reads end before their storage goes

  io::completion<std::size_t> set{std::unexpected(io::error::closed), {}};
  std::vector<std::unique_ptr<read>> reads;
};

} // namespace

TEST_CASE("xhci: an endpoint not dropped by SET_CONFIGURATION keeps its ring") {
  notified f;
  f.still_works();
  auto& read = f.start_read();
  REQUIRE(!read.done);
  f.dev.hang_commands = true;
  f.configure_again(); // the drop is sent, without the endpoint that is read
  REQUIRE(f.notify(read));
  f.dev.release_commands();
  f.spin(10);
  CHECK(f.others_get_other_rings(notify_dci));
  CHECK(f.notified_after_clear());
}

TEST_CASE("xhci: a transfer for an endpoint that is being dropped configures it again") {
  notified f;
  REQUIRE(f.notified_once());
  f.dev.hang_commands = true;
  f.configure_again();
  auto& read = f.start_read(); // the endpoint is idle, and in the drop
  REQUIRE(!read.done);
  f.dev.release_commands();
  f.spin(10);
  CHECK(!f.dev.endpoint_enabled(f.slot, 5)); // (the data endpoint had no transfer)
  CHECK(f.dev.endpoint_enabled(f.slot, notify_dci));
  CHECK(f.notify(read));
}

TEST_CASE("xhci: endpoints that SET_CONFIGURATION could not drop keep their rings") {
  notified f;
  REQUIRE(f.notified_once());
  f.dev.fail_next[configure] = xhci::cc::resource;
  f.configure_again();
  REQUIRE(f.drv.stats().command_failures == 1u);
  CHECK(f.others_get_other_rings(notify_dci));
  CHECK(f.notified_once()); // dropped and added (the fixture checks the toggles)
}

TEST_CASE("xhci: an endpoint whose reconfiguration is refused keeps its ring") {
  notified f;
  auto& read = f.start_read();
  f.configure_again(); // it is read: it is reconfigured by its next transfer
  REQUIRE(f.notify(read));
  f.dev.fail_next[configure] = xhci::cc::bandwidth;
  const auto& refused = f.start_read();
  REQUIRE(refused.done);
  REQUIRE(!refused.status);
  CHECK(refused.status.error() == io::error::no_buffer_space);
  CHECK(f.others_get_other_rings(notify_dci));
  CHECK(f.notified_after_clear());
}

TEST_CASE("xhci: a driver that is wedged sends no more commands") {
  pipes f;
  ecm_model second(ecm_at(usb::speed::high));
  make_speed(second, usb::speed::high);
  usb::device other;
  f.dev.attach(f.port + 1, &second);
  REQUIRE(enumerate_on(f, f.port + 1, 2, other).has_value());
  f.dev.halt_sticks = true;
  f.dev.fail_next[xhci::trb_type::disable_slot] = xhci::cc::trb;
  f.dev.detach(f.port);
  f.dev.detach(f.port + 1);
  f.spin(5);
  REQUIRE(f.drv.wedged());
  CHECK_EQ(f.dev.command_counts[xhci::trb_type::disable_slot], 1u);
  f.dev.halt_sticks = false;
}
