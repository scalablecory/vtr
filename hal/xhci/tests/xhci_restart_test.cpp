// Stop Endpoint answered with Context State: an endpoint that starts later than its
// doorbell (late_start.hpp, from Linux's notes on real controllers) may still run the
// canceled transfer, so its buffer stays with the driver, which sends the stop again,
// paced and for a bounded time; what proves that it does not run, and what ends the wait.
#include "fixture.hpp"

#include <algorithm>
#include <cstring>

using namespace xt;

namespace {

constexpr unsigned in_dci = 5; // IN 2
constexpr std::uint8_t stop = xhci::trb_type::stop_endpoint;
constexpr unsigned late_never = xhci::testing::late_start::never;

// The bulk IN endpoint left Stopped by a canceled read, and the next doorbell on it late.
struct restarting : pipes {
  restarting(unsigned steps, bool at_failed_stop = false) {
    io::cancel_source src;
    waiting_read r(*this, src.token());
    first_td = dev.dequeue(slot, in_dci);
    src.request_cancel();
    spin(10);
    REQUIRE(r.failed_with(io::error::canceled));
    REQUIRE(dev.endpoint_state(slot, in_dci) == xhci::ep_ctx::stopped);
    stops = dev.command_counts[stop];
    dev.late.on = true;
    dev.late.steps = steps;
    dev.late.at_failed_stop = at_failed_stop;
  }
  unsigned stops_sent() { return dev.command_counts[stop] - stops; }
  // A transfer event for the endpoint, naming the TRB at `at`.
  void event(std::uint64_t at, std::uint8_t code) {
    dev.inject({at, std::uint32_t{code} << 24,
                xhci::ctl::type(xhci::trb_type::transfer_event) | xhci::ctl::slot(slot) |
                    xhci::ctl::endpoint(in_dci)});
  }
  std::uint64_t first_td = 0; // the TRB of the canceled read
  unsigned stops = 0;         // Stop Endpoint commands before
};

TEST_CASE("xhci: an endpoint that starts late keeps the buffer until it has stopped") {
  restarting f(60);
  io::cancel_source src;
  waiting_read r(f, src.token());
  src.request_cancel();
  f.spin(30);
  // It says Stopped, and the stop failed.
  CHECK(f.dev.endpoint_state(f.slot, in_dci) == xhci::ep_ctx::stopped);
  CHECK(f.drv.stats().stop_retries >= 2u);
  CHECK(!r.done);
  CHECK_EQ(f.dma.buffers(), 1);
  f.spin(100);
  REQUIRE(r.failed_with(io::error::canceled));
  CHECK(!r.out.buffer.empty());
  CHECK_EQ(f.dma.buffers(), 0);
  // One for each read, though every poll between saw that this one is canceled.
  CHECK_EQ(f.drv.stats().cancels, 2u);
  CHECK(f.drv.ready());
  CHECK(f.drv.next_due() == time::instant::max());
  f.dev.late.on = false;
  f.still_works();
}

TEST_CASE("xhci: an endpoint that starts late and gets its data delivers it") {
  restarting f(60);
  io::cancel_source src;
  waiting_read r(f, src.token());
  src.request_cancel();
  f.fn.to_host.push_back(usb::testing::bytes(100, std::byte{0x5a}));
  f.spin(30);
  CHECK(!r.done);
  // The write comes after two stops failed on a Stopped endpoint: into the driver's buffer.
  f.spin(60);
  REQUIRE(r.done);
  REQUIRE(r.out.status.has_value());
  CHECK_EQ(*r.out.status, 100u);
  CHECK_EQ(std::to_integer<unsigned>(r.storage[0]), 0x5au);
  f.dev.late.on = false;
  f.still_works();
}

TEST_CASE("xhci: an endpoint that says Running after a failed stop is stopped again") {
  restarting f(late_never, true);
  io::cancel_source src;
  waiting_read r(f, src.token());
  src.request_cancel();
  f.drv.poll();
  f.drv.poll();
  CHECK(f.dev.endpoint_state(f.slot, in_dci) == xhci::ep_ctx::running);
  CHECK(!r.done);
  CHECK(f.drv.ready());
  f.spin(40);
  REQUIRE(r.failed_with(io::error::canceled));
  CHECK(!r.out.buffer.empty());
  CHECK_EQ(f.drv.stats().stop_retries, 1u);
  CHECK_EQ(f.stops_sent(), 2u);
  // The next transfer that has to wait has the whole stop_limit again.
  f.tick.t = f.tick.t + time::seconds(1);
  io::cancel_source again;
  waiting_read later(f, again.token());
  again.request_cancel();
  f.spin(40);
  REQUIRE(later.failed_with(io::error::canceled));
  CHECK_EQ(f.drv.stats().stop_retries, 2u);
  CHECK(f.drv.ready());
  f.dev.late.on = false;
  f.still_works();
}

TEST_CASE("xhci: an endpoint that runs on after an error event is stopped again") {
  pipes f;
  waiting_read r(f);
  f.dev.inject({f.dev.dequeue(f.slot, in_dci), std::uint32_t{xhci::cc::data_buffer} << 24,
                xhci::ctl::type(xhci::trb_type::transfer_event) | xhci::ctl::slot(f.slot) |
                    xhci::ctl::endpoint(in_dci)});
  f.dev.fail_next[stop] = xhci::cc::context_state;
  f.spin(4);
  CHECK(!r.done);
  CHECK_EQ(f.drv.stats().stop_retries, 1u);
  CHECK_EQ(f.dma.buffers(), 1);
  f.spin(40);
  REQUIRE(r.failed_with(io::error::io_failure));
  f.still_works();
}

TEST_CASE("xhci: an endpoint that never settles is asked every stop_recheck, for stop_limit") {
  restarting f(late_never);
  const std::size_t free = f.pool.available();
  io::cancel_source src;
  waiting_read r(f, src.token());
  src.request_cancel();
  f.drv.poll();
  f.drv.poll();
  REQUIRE(f.drv.stats().stop_retries == 1u);
  const time::instant first = f.tick.t;
  CHECK(f.drv.next_due() <= first + xhci::stop_recheck);
  CHECK(f.drv.next_due() > first);
  while (!r.done && f.tick.t < first + time::seconds(1))
    f.drv.poll();
  REQUIRE(r.closed());
  const time::duration took = f.tick.t - first;
  // (the fixture's clock moves 100 us at each look)
  CHECK(took >= xhci::stop_limit - time::milliseconds(1));
  CHECK(took <= xhci::stop_limit + time::milliseconds(4));
  CHECK(f.stops_sent() <= 101u);
  CHECK(f.stops_sent() >= 50u);
  CHECK_EQ(f.drv.stats().stop_timeouts, 1u);
  CHECK(!f.drv.ready());
  CHECK(!f.dev.running());
  CHECK(!f.drv.wedged()); // it halted, so the buffer is back
  CHECK(f.drv.next_due() == time::instant::max());
  r.out.buffer = {};
  CHECK_EQ(f.pool.available(), free);
  f.init();
  REQUIRE(f.ok);
  f.dev.late.on = false;
  f.connect();
  f.still_works();
}

TEST_CASE("xhci: another device works on while an endpoint does not settle") {
  restarting f(late_never);
  ecm_model other(ecm_at(usb::speed::high));
  make_speed(other, usb::speed::high);
  constexpr unsigned other_port = usb2_port + 1;
  f.dev.attach(other_port, &other);
  f.dev.late.on = false;
  usb::device d;
  REQUIRE(enumerate_on(f, other_port, 2, d).has_value());
  REQUIRE(request(f, d.ep0, usb::set_configuration(2), f.pool.try_acquire()).status);
  f.dev.late.on = true;
  io::cancel_source src;
  waiting_read r(f, src.token());
  src.request_cancel();
  f.spin(20);
  REQUIRE(f.drv.stats().stop_retries >= 1u);
  // Control transfers, a new endpoint (a command of its own), and its data.
  REQUIRE(request(f, d.ep0, usb::set_interface(1, 1), f.pool.try_acquire()).status);
  usb::pipe out = f.out;
  out.address = 2;
  const auto sent = f.transfer(out, f.data(100));
  REQUIRE(sent.status.has_value());
  CHECK_EQ(other.from_host.size(), 1u);
  CHECK(!r.done);
  CHECK(f.drv.ready());
  // With a command outstanding, the stop due sooner still sets next_due().
  const auto retries = f.drv.stats().stop_retries;
  while (f.drv.stats().stop_retries == retries && f.drv.ready())
    f.drv.poll();
  f.dev.hang_commands = true;
  f.drv.set_port_reset(other_port, true); // Disable Slot
  f.drv.poll();
  CHECK(f.drv.next_due() <= f.tick.t + xhci::stop_recheck);
  f.drv.shutdown();
  CHECK(r.closed());
}

TEST_CASE("xhci: data that comes while the stop is under way is delivered, with no retry") {
  // The stop then fails, and the endpoint says Running: it has no transfer any more.
  pipes f;
  io::cancel_source src;
  waiting_read r(f, src.token());
  f.dev.hang_commands = true;
  src.request_cancel();
  f.drv.poll();
  f.fn.to_host.push_back(usb::testing::bytes(100, std::byte{4}));
  f.dev.step();
  f.dev.fail_next[stop] = xhci::cc::context_state;
  f.dev.release_commands();
  f.spin(10);
  REQUIRE(r.done);
  REQUIRE(r.out.status.has_value());
  CHECK_EQ(*r.out.status, 100u);
  CHECK(f.drv.ready());
  CHECK_EQ(f.drv.stats().stop_retries, 0u);
  CHECK_EQ(f.dev.command_counts[xhci::trb_type::set_tr_dequeue], 0u);
  f.still_works();
}

TEST_CASE("xhci: a bus error while the stop is under way resets the endpoint as an error does") {
  // The stop finds it Halted; the reset keeps the toggle (the model checks both).
  pipes f;
  io::cancel_source src;
  waiting_read r(f, src.token());
  f.dev.hang_commands = true;
  src.request_cancel();
  f.drv.poll();
  f.fn.to_host.push_back(usb::testing::bytes(100, std::byte{4}));
  f.dev.error_next_packet = 1;
  f.dev.step();
  f.dev.release_commands();
  f.spin(10);
  REQUIRE(r.failed_with(io::error::io_failure));
  CHECK_EQ(f.drv.stats().resets, 1u);
  CHECK_EQ(f.drv.stats().stop_retries, 0u);
  CHECK(f.drv.ready());
}

TEST_CASE("xhci: Stopped is proof once an event has shown that the transfer ran") {
  restarting f(late_never);
  waiting_read r(f);
  f.event(f.dev.dequeue(f.slot, in_dci), xhci::cc::data_buffer);
  f.spin(10);
  REQUIRE(r.failed_with(io::error::io_failure));
  CHECK_EQ(f.stops_sent(), 1u);
  CHECK_EQ(f.drv.stats().stop_retries, 0u);
  CHECK(!r.out.buffer.empty());
}

TEST_CASE("xhci: a late event of the transfer before shows nothing about this one") {
  restarting f(late_never);
  io::cancel_source src;
  waiting_read r(f, src.token());
  REQUIRE(f.dev.dequeue(f.slot, in_dci) != f.first_td);
  const auto strays = f.drv.stats().stray_events;
  for (const std::uint8_t code : {xhci::cc::data_buffer, xhci::cc::success, xhci::cc::stall})
    f.event(f.first_td, code);
  src.request_cancel();
  f.spin(30);
  CHECK_EQ(f.drv.stats().stray_events, strays + 3);
  CHECK(!r.done);
  CHECK(f.drv.stats().stop_retries >= 2u);
  CHECK_EQ(f.dma.buffers(), 1);
  f.drv.shutdown();
  CHECK(r.closed());
}

TEST_CASE("xhci: a Stopped event is the stop's answer, and shows no run") {
  restarting f(late_never);
  io::cancel_source src;
  waiting_read r(f, src.token());
  f.event(f.dev.dequeue(f.slot, in_dci), xhci::cc::stopped_length_invalid);
  src.request_cancel();
  f.spin(30);
  CHECK(!r.done);
  CHECK(f.drv.stats().stop_retries >= 2u);
  f.drv.shutdown();
  CHECK(r.closed());
}

TEST_CASE("xhci: no stop is sent for an endpoint with no transfer on its ring") {
  restarting f(late_never);
  io::cancel_source src;
  src.request_cancel();
  const auto r = f.transfer(f.in, f.pool.try_acquire(), src.token());
  REQUIRE(!r.status);
  CHECK(r.status.error() == io::error::canceled);
  CHECK_EQ(f.stops_sent(), 0u);
  CHECK(f.drv.next_due() == time::instant::max());
}

TEST_CASE("xhci: what the endpoint's context proves after a Context State error") {
  struct row {
    std::uint32_t state;
    bool proof;
  };
  for (const row& x : {row{xhci::ep_ctx::error, true}, row{xhci::ep_ctx::halted, true},
                       row{xhci::ep_ctx::disabled, false}, row{5, false}, row{7, false}}) {
    pipes f;
    io::cancel_source src;
    waiting_read r(f, src.token());
    std::uint64_t context = 0;
    std::memcpy(&context, f.dma.reach(f.dev.dcbaap() + 8 * f.slot, 8, false), sizeof(context));
    std::byte* shown = f.dma.reach(context + in_dci * f.drv.context_bytes(), 4, true);
    REQUIRE(shown != nullptr);
    std::memcpy(shown, &x.state, sizeof(x.state));
    f.dev.fail_next[stop] = xhci::cc::context_state;
    src.request_cancel();
    f.spin(5); // the stop, a reset and a new dequeue pointer, before a stop is due again
    CHECK_EQ(f.drv.stats().stop_retries, x.proof ? 0u : 1u);
    CHECK_EQ(r.done, x.proof);
    f.spin(40);
    REQUIRE(r.failed_with(io::error::canceled));
    CHECK(f.drv.ready());
  }
}

TEST_CASE("xhci: a disconnect ends the wait for an endpoint to stop") {
  restarting f(late_never);
  io::cancel_source src;
  waiting_read r(f, src.token());
  src.request_cancel();
  f.spin(20);
  REQUIRE(!r.done);
  f.dev.detach(f.port);
  f.spin(10);
  REQUIRE(r.failed_with(io::error::not_connected));
  CHECK(!r.out.buffer.empty());
  CHECK_EQ(f.drv.stats().slots_disabled, 1u);
  CHECK(f.drv.ready());
  CHECK_EQ(f.dma.live(), 1);
  f.spin(20);
  CHECK(f.drv.next_due() == time::instant::max());
}

TEST_CASE("xhci: a shutdown ends the wait for an endpoint to stop") {
  for (const bool halts : {true, false}) {
    restarting f(late_never);
    io::cancel_source src;
    waiting_read r(f, src.token());
    src.request_cancel();
    while (f.drv.stats().stop_retries < 2)
      f.drv.poll();
    REQUIRE(!r.done);
    f.dev.halt_sticks = !halts;
    f.drv.shutdown();
    REQUIRE(r.closed());
    CHECK_EQ(f.drv.next_due() == time::instant::max(), halts);
    CHECK_EQ(r.out.buffer.empty(), !halts);
    CHECK_EQ(f.drv.wedged(), !halts);
    CHECK_EQ(f.dma.live(), halts ? 0 : 3);
    f.dev.halt_sticks = false;
  }
}

TEST_CASE("xhci: a lost completion of a stop sent again falls under the command limit") {
  restarting f(late_never);
  io::cancel_source src;
  waiting_read r(f, src.token());
  src.request_cancel();
  f.spin(20);
  REQUIRE(!r.done);
  f.dev.hang_commands = true;
  const time::instant from = f.tick.t;
  while (!r.done && f.tick.t < from + time::seconds(10))
    f.drv.poll();
  REQUIRE(r.closed());
  CHECK_EQ(f.drv.stats().command_timeouts, 1u);
  CHECK_EQ(f.drv.stats().stop_timeouts, 0u);
  CHECK(f.tick.t - from <= xhci::command_limit + time::milliseconds(3));
}

} // namespace
