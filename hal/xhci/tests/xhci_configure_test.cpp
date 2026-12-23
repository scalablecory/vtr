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
    io::cancel_source stop;
    bool done = false;
  };
  read& start_read(unsigned endpoint = 1, int settle = 10) {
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
    r.buffer.append(1); // so it is mapped both ways, and has to be unmapped so
    r.token = r.stop.token();
    r.on_complete = [](usb::transfer& t) noexcept { static_cast<read&>(t).done = true; };
    drv.submit(r);
    spin(settle);
    return r;
  }
  // The device has something to say: the read that waits ends, with it.
  bool notify(read& r) {
    fn.notifications.push_back(usb::testing::bytes(8, std::byte{1}));
    spin(10);
    return r.done && r.status && *r.status == 8;
  }
  bool notified_once() { return notify(start_read()); }
  void begin(usb::setup_packet request) {
    start_detached(control_task(drv, ex, d.ep0, request, lease{}, set));
  }
  // SET_CONFIGURATION succeeds; the command that drops the idle endpoints is issued, and
  // waits when the model's commands hang.
  void configure_again() {
    begin(usb::set_configuration(2));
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
  auto& stopped = f.dev.command_counts[xhci::trb_type::set_tr_dequeue];
  const unsigned before = stopped;
  f.begin(usb::set_configuration(2));
  for (int i = 0; i < 10 && stopped == before; ++i)
    f.spin(1); // the read is stopped, before the request
  f.dev.hang_commands = true;
  f.spin(10); // the drop is sent, without the endpoint that is read
  REQUIRE(!read.done);
  read.stop.request_cancel();
  f.spin(10);
  REQUIRE(read.done); // (it was on no ring)
  f.dev.release_commands();
  f.spin(10);
  CHECK(f.others_get_other_rings(notify_dci));
  CHECK(f.notified_once());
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
  const auto& refused = f.start_read();
  f.dev.fail_next[configure] = xhci::cc::bandwidth;
  f.configure_again(); // (no endpoint is idle, so its reconfiguration is the first command)
  REQUIRE(refused.done);
  REQUIRE(!refused.status);
  CHECK(refused.status.error() == io::error::no_buffer_space);
  CHECK(f.others_get_other_rings(notify_dci));
  CHECK(f.notified_once());
}

TEST_CASE("xhci: a read that waits through a request that resets its toggle loses no packet") {
  for (const auto& request :
       {usb::set_configuration(2), usb::set_interface(0, 0), usb::clear_halt(0x81)}) {
    notified f;
    REQUIRE(f.notified_once()); // both toggles at DATA1
    auto& read = f.start_read();
    f.begin(request);
    f.spin(10);
    CHECK_EQ(f.drv.stats().set_aside, 1u);
    REQUIRE(!read.done);
    CHECK(f.notify(read));
    CHECK(f.notified_once());
    CHECK_EQ(f.dev.toggle_mismatches, 0u);
  }
}

TEST_CASE("xhci: a request leaves a read alone whose toggle it does not reset") {
  notified f;
  // The driver knows an interface's endpoints from the descriptors it has seen.
  for (std::uint8_t index = 0; index < 2; ++index)
    REQUIRE(request(f, f.d.ep0, usb::get_descriptor(usb::descriptor::configuration, index, 255),
                    f.pool.try_acquire())
                .status);
  f.configure_again();
  f.begin(usb::set_interface(1, 1));
  f.spin(10);
  f.still_works();
  auto& read = f.start_read();
  f.begin(usb::clear_halt(0x82)); // the data endpoint's
  f.spin(10);
  f.begin(usb::set_interface(1, 1));
  f.spin(10);
  CHECK_EQ(f.drv.stats().set_aside, 0u);
  CHECK(f.notify(read));
  f.still_works();
}

TEST_CASE("xhci: a read goes on after a request that the device refused") {
  notified f;
  REQUIRE(f.notified_once());
  auto& read = f.start_read();
  f.fn.stall_everything = true;
  f.begin(usb::set_configuration(2));
  f.spin(20);
  f.fn.stall_everything = false;
  REQUIRE(!f.set.status);
  CHECK_EQ(f.drv.stats().set_aside, 1u);
  CHECK(f.notify(read)); // at DATA1, where both toggles are
  CHECK(f.notified_once());
  CHECK_EQ(f.dev.toggle_mismatches, 0u);
}

TEST_CASE("xhci: a read goes on when the request it was stopped for is canceled") {
  notified f;
  REQUIRE(f.notified_once());
  auto& read = f.start_read();
  notified::read request;
  request.pipe = f.d.ep0;
  request.p = &request.pipe;
  request.setup = usb::set_configuration(2);
  request.token = request.stop.token();
  request.on_complete = [](usb::transfer& t) noexcept {
    static_cast<notified::read&>(t).done = true;
  };
  f.dev.hang_commands = true;
  f.drv.submit(request);
  f.spin(10);
  request.stop.request_cancel();
  f.spin(10);
  REQUIRE(request.done); // it was never sent
  REQUIRE(!read.done);
  f.dev.release_commands();
  f.spin(10);
  CHECK(f.notify(read));
  CHECK(f.notified_once());
}

TEST_CASE("xhci: a read submitted while a request resets its toggle waits for it") {
  notified f;
  REQUIRE(f.notified_once());
  for (std::uint8_t i = 1; i <= 2; ++i) // both can come at once
    f.fn.notifications.push_back(usb::testing::bytes(8, std::byte{i}));
  f.begin(usb::clear_halt(0x81));
  auto& read = f.start_read(1, 0);
  f.drv.poll();
  CHECK(!f.set.status); // the request is on its ring, and nothing has moved
  f.spin(20);
  CHECK(read.done);
  CHECK(f.start_read().done);
  CHECK_EQ(f.dev.toggle_mismatches, 0u);
}

TEST_CASE("xhci: a read canceled while it is stopped for a request is canceled") {
  notified f;
  auto& read = f.start_read();
  f.dev.hang_commands = true;
  const unsigned requests = f.fn.requests;
  f.begin(usb::set_configuration(2));
  f.spin(10);
  CHECK_EQ(f.fn.requests, requests); // the device sees it only after the stop
  read.stop.request_cancel();
  f.spin(10);
  CHECK(!read.done); // the controller may still have the buffer
  f.dev.release_commands();
  f.spin(20);
  REQUIRE(read.done);
  REQUIRE(!read.status);
  CHECK(read.status.error() == io::error::canceled);
  CHECK(read.buffer.size() == 1u); // what it held before
  CHECK(f.set.status.has_value());
  CHECK(f.notified_once());
}

TEST_CASE("xhci: a read that has part of its data when such a request comes fails") {
  for (const bool canceled : {false, true}) {
    notified f;
    f.still_works();
    const auto held = f.pool.available();
    io::cancel_source stop;
    io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
    start_detached(transfer_task(f.drv, f.in, f.pool.try_acquire(), stop.token(), out));
    f.spin(2);
    f.fn.to_host.push_back(usb::testing::bytes(1000, std::byte{7})); // two packets
    f.dev.step();                                                    // the first
    f.dev.hang_commands = true;
    f.begin(usb::set_interface(1, 1));
    f.drv.poll();
    if (canceled)
      stop.request_cancel();
    f.dev.release_commands(); // the read is stopped before the second can come
    f.spin(20);
    REQUIRE(!out.status);
    CHECK(out.status.error() == (canceled ? io::error::canceled : io::error::io_failure));
    CHECK_EQ(f.drv.stats().set_aside, 0u);
    out.buffer = {};
    CHECK_EQ(f.pool.available(), held);
    CHECK(f.set.status.has_value());
  }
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
