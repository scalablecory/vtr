// The xHCI driver's error paths against the register model: stalls (Reset Endpoint without
// TSP, Set TR Dequeue Pointer), babble and transaction errors (TSP), other completion
// codes (Stop Endpoint first), cancellation (Stop Endpoint; the buffer stays with the
// controller until the stop), a cancellation that races the completion, stray and forged
// events, failed commands, a command that never completes, host system errors, DMA refusals
// and shutdown with transfers in flight.
#include "fixture.hpp"

#include <vtr/testing/error_texts.hpp>

using namespace xt;

TEST_CASE("xhci: each error of init has words") {
  using xhci::init_error;
  CHECK_EQ(testing::error_text_fault(init_error::no_device, init_error::no_memory), "");
}

namespace {

// --- endpoint errors ---------------------------------------------------------------------------

TEST_CASE("xhci: a stalled bulk endpoint completes with unsupported and is reset to DATA0") {
  pipes f;
  REQUIRE(f.transfer(f.out, f.data(100)).status.has_value()); // OUT toggle now DATA1
  f.fn.halted_out = true;
  auto r = f.transfer(f.out, f.data(100));
  REQUIRE(!r.status);
  CHECK(r.status.error() == io::error::unsupported);
  CHECK_EQ(f.drv.stats().stalls, 1u);
  CHECK_EQ(f.dev.command_counts[xhci::trb_type::reset_endpoint], 1u);
  CHECK_EQ(f.dev.command_counts[xhci::trb_type::set_tr_dequeue], 1u);
  // The buffer came back with the error (not reused by the controller).
  CHECK_EQ(r.buffer.size(), 100u);
  // The class driver clears the halt (the device's toggle back to DATA0).
  REQUIRE(request(f, f.d.ep0, usb::clear_halt(0x02), f.pool.try_acquire()).status);
  f.still_works();
}

TEST_CASE("xhci: a stalled control request completes with unsupported, and EP0 goes on") {
  pipes f;
  // An unknown standard request: the model's function stalls it.
  const usb::setup_packet s{usb::request_type::in, 0x55, 0, 0, 8};
  auto r = request(f, f.d.ep0, s, f.pool.try_acquire());
  REQUIRE(!r.status);
  CHECK(r.status.error() == io::error::unsupported);
  auto g = request(f, f.d.ep0, usb::get_descriptor(usb::descriptor::device, 0, 18),
                   f.pool.try_acquire());
  REQUIRE(g.status.has_value());
  CHECK_EQ(*g.status, 18u);
}

TEST_CASE("xhci: babble and transaction errors keep the toggle (TSP) and the pipe goes on") {
  pipes f;
  // One packet in first: both IN toggles at DATA1, so a reset that lost the TSP shows.
  f.fn.to_host.push_back(usb::testing::bytes(100, std::byte{1}));
  REQUIRE(f.transfer(f.in, f.pool.try_acquire()).status.has_value());
  // Transaction error on the IN endpoint.
  f.dev.error_next_packet = 1;
  f.fn.to_host.push_back(usb::testing::bytes(100, std::byte{1}));
  auto r = f.transfer(f.in, f.pool.try_acquire());
  REQUIRE(!r.status);
  CHECK(r.status.error() == io::error::io_failure);
  CHECK_EQ(f.drv.stats().transaction_errors, 1u);
  // The frame is still at the device; the next read takes it with the toggles in step.
  auto again = f.transfer(f.in, f.pool.try_acquire());
  REQUIRE(again.status.has_value());
  CHECK_EQ(*again.status, 100u);
  // Babble: a control IN that ran past its data stage.
  f.dev.babble_next_control = true;
  auto b = request(f, f.d.ep0, usb::get_descriptor(usb::descriptor::device, 0, 18),
                   f.pool.try_acquire());
  REQUIRE(!b.status);
  CHECK(b.status.error() == io::error::message_too_long);
  CHECK_EQ(f.drv.stats().babble, 1u);
  f.still_works();
}

TEST_CASE("xhci: an IN packet past the endpoint's size is babble") {
  pipes f;
  f.fn.raw_to_host.push_back(usb::testing::bytes(f.in.max_packet + 1, std::byte{7}));
  auto r = f.transfer(f.in, f.pool.try_acquire());
  REQUIRE(!r.status);
  CHECK(r.status.error() == io::error::message_too_long);
  f.still_works();
}

TEST_CASE("xhci: other completion codes stop the endpoint and move past the TD") {
  pipes f;
  // A data buffer error on the running TD (the device NAKs, so it stays running). The
  // endpoint is not halted: Stop Endpoint, then Set TR Dequeue Pointer, then the transfer
  // completes, and the frame is not sent later from a stale TD.
  f.fn.nak_bulk_out = true;
  io::completion<std::size_t> o{std::unexpected(io::error::closed), {}};
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(transfer_task(f.drv, f.out, f.data(100), {}, o), &hook);
  f.spin(10);
  REQUIRE(!hook.done);
  const unsigned dci = 4; // OUT 2
  f.dev.inject({f.dev.dequeue(f.slot, dci), std::uint32_t{xhci::cc::data_buffer} << 24,
                xhci::ctl::type(xhci::trb_type::transfer_event) | xhci::ctl::slot(f.slot) |
                    xhci::ctl::endpoint(dci)});
  f.spin(20);
  REQUIRE(hook.done);
  REQUIRE(!o.status);
  CHECK(o.status.error() == io::error::io_failure);
  CHECK_EQ(f.drv.stats().other_errors, 1u);
  CHECK_EQ(f.dev.command_counts[xhci::trb_type::stop_endpoint], 1u);
  CHECK_EQ(f.dev.command_counts[xhci::trb_type::set_tr_dequeue], 1u);
  f.fn.nak_bulk_out = false;
  f.spin(20);
  CHECK(f.fn.from_host.empty());
  f.still_works();
}

// --- what a failed OUT left behind ---------------------------------------------------------------

// A bulk OUT driven by hand.
struct out_transfer : usb::transfer {
  out_transfer(pipes& f, std::size_t bytes) {
    p = &f.out;
    buffer = f.data(bytes);
    token = stop.token();
    on_complete = [](usb::transfer& t) noexcept { static_cast<out_transfer&>(t).done = true; };
  }
  io::cancel_source stop;
  bool done = false;
};

TEST_CASE("xhci: a canceled OUT says whether the device took none of it") {
  struct outcome {
    std::size_t bytes;
    bool some; // a packet taken before the device NAKs
    bool untouched;
  };
  for (const outcome& x :
       {outcome{1200, false, true}, outcome{1200, true, false}, outcome{0, false, false}}) {
    pipes f; // 512-byte packets
    f.still_works();
    out_transfer t(f, x.bytes);
    f.fn.nak_bulk_out = !x.some;
    f.drv.submit(t);
    f.drv.poll();
    f.drv.poll(); // the TD is on the ring
    if (x.some)
      f.dev.step();
    f.fn.nak_bulk_out = true;
    f.spin(10);
    CHECK(!t.done);
    t.stop.request_cancel();
    f.spin(20);
    REQUIRE(t.done);
    REQUIRE(!t.status);
    CHECK(t.status.error() == io::error::canceled);
    CHECK_EQ(t.untouched, x.untouched);
    f.fn.nak_bulk_out = false;
  }
}

TEST_CASE("xhci: an OUT that never reached its ring took nothing") {
  pipes f;
  f.fn.nak_bulk_out = true;
  out_transfer running(f, 100), waiting(f, 100);
  usb::pipe same = f.out; // a second pipe on the endpoint: it waits in the driver, not the queue
  waiting.p = &same;
  f.drv.submit(running);
  f.drv.submit(waiting);
  f.spin(10);
  waiting.stop.request_cancel();
  f.spin(10);
  REQUIRE(waiting.done && !waiting.status);
  CHECK(waiting.untouched);
  running.stop.request_cancel();
  f.spin(20);
  REQUIRE(running.done);
  f.fn.nak_bulk_out = false;
  f.dma.capacity = 0;
  out_transfer unmapped(f, 100);
  f.drv.submit(unmapped);
  f.spin(20);
  f.dma.capacity = -1;
  REQUIRE(unmapped.done && !unmapped.status);
  CHECK(unmapped.status.error() == io::error::no_buffer_space);
  CHECK(unmapped.untouched);
  f.still_works();
}

TEST_CASE("xhci: an OUT refused at its start took nothing") {
  pipes f;
  f.fn.halted_out = true;
  out_transfer refused(f, 1200);
  f.drv.submit(refused);
  f.spin(20);
  REQUIRE(refused.done && !refused.status);
  CHECK(refused.status.error() == io::error::unsupported);
  CHECK(refused.untouched);
  REQUIRE(request(f, f.d.ep0, usb::clear_halt(0x02), f.pool.try_acquire()).status);
  f.still_works();
}

TEST_CASE("xhci: an OUT that stalls after a packet, or fails on the bus, may have been taken") {
  for (const bool stall : {true, false}) {
    pipes f;
    f.fn.nak_bulk_out = true;
    out_transfer t(f, 1200);
    f.drv.submit(t);
    f.spin(5);
    f.fn.nak_bulk_out = false;
    if (stall)
      f.dev.step(); // one packet of three
    f.fn.halted_out = stall;
    f.fn.error_bulk_out = !stall;
    f.spin(20);
    REQUIRE(t.done && !t.status);
    CHECK(t.status.error() == (stall ? io::error::unsupported : io::error::io_failure));
    CHECK(!t.untouched);
    f.fn.error_bulk_out = false;
  }
}

// --- cancellation ------------------------------------------------------------------------------

TEST_CASE("xhci: a canceled read completes after Stop Endpoint, with its buffer") {
  pipes f;
  io::cancel_source src;
  io::completion<std::size_t> o{std::unexpected(io::error::closed), {}};
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(transfer_task(f.drv, f.in, f.pool.try_acquire(), src.token(), o), &hook);
  f.spin(10); // the TD is on the ring; the device NAKs
  CHECK(!hook.done);
  CHECK_EQ(f.drv.running(), 1u);
  f.dev.hang_commands = true; // the stop does not complete yet
  src.request_cancel();
  f.spin(10);
  CHECK(!hook.done); // the controller may still write the buffer
  CHECK_EQ(f.dma.buffers(), 1);
  f.dev.release_commands();
  f.spin(10);
  REQUIRE(hook.done);
  REQUIRE(!o.status);
  CHECK(o.status.error() == io::error::canceled);
  CHECK(o.buffer.capacity() > 0);
  CHECK_EQ(f.dma.buffers(), 0);
  CHECK_EQ(f.drv.stats().cancels, 1u);
  f.still_works();
}

TEST_CASE("xhci: a transfer that completes before its stop delivers its data") {
  pipes f;
  io::cancel_source src;
  io::completion<std::size_t> o{std::unexpected(io::error::closed), {}};
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(transfer_task(f.drv, f.in, f.pool.try_acquire(), src.token(), o), &hook);
  f.spin(10);
  // The data arrives in the same step as the cancel: the transfer event is first in the
  // ring, then the stop.
  f.fn.to_host.push_back(usb::testing::bytes(100, std::byte{4}));
  f.dev.step();
  src.request_cancel();
  f.spin(20);
  REQUIRE(hook.done);
  REQUIRE(o.status.has_value());
  CHECK_EQ(*o.status, 100u);
  // The stop the cancel asked for is not sent for a TD that is already done.
  CHECK_EQ(f.dev.command_counts[xhci::trb_type::stop_endpoint], 0u);
  f.still_works();
  CHECK_EQ(f.dev.command_counts[xhci::trb_type::stop_endpoint], 0u);
}

TEST_CASE("xhci: a TD that completes while its stop waits for the command ring sends none") {
  pipes f;
  struct hook_t : detached_hook {
    bool done = false;
  };
  const auto on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  // A read waits on the ring (the device NAKs).
  io::cancel_source src;
  io::completion<std::size_t> in{std::unexpected(io::error::closed), {}};
  hook_t in_hook;
  in_hook.on_done = on_done;
  start_detached(transfer_task(f.drv, f.in, f.pool.try_acquire(), src.token(), in), &in_hook);
  f.spin(10);
  // The first write holds the command ring with its endpoint's Configure Endpoint.
  f.dev.hang_commands = true;
  io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
  hook_t out_hook;
  out_hook.on_done = on_done;
  start_detached(transfer_task(f.drv, f.out, f.data(100), {}, out), &out_hook);
  f.spin(10);
  REQUIRE(!out_hook.done);
  // The read is canceled (its stop waits), then its data arrives first.
  src.request_cancel();
  f.spin(5);
  f.fn.to_host.push_back(usb::testing::bytes(100, std::byte{5}));
  f.spin(10);
  REQUIRE(in_hook.done);
  REQUIRE(in.status.has_value());
  CHECK_EQ(*in.status, 100u);
  f.dev.release_commands();
  f.spin(20);
  REQUIRE(out_hook.done);
  CHECK(out.status.has_value());
  CHECK_EQ(f.dev.command_counts[xhci::trb_type::stop_endpoint], 0u);
  f.still_works();
}

TEST_CASE("xhci: a transfer canceled before it reaches a ring completes at once") {
  pipes f;
  io::cancel_source src;
  src.request_cancel();
  auto r = f.transfer(f.in, f.pool.try_acquire(), src.token());
  REQUIRE(!r.status);
  CHECK(r.status.error() == io::error::canceled);
  CHECK_EQ(f.drv.stats().cancels, 0u);
  f.still_works();
}

// --- events ------------------------------------------------------------------------------------

TEST_CASE("xhci: stray, forged and unknown events are counted and ignored") {
  pipes f;
  namespace ctl = xhci::ctl;
  namespace trb_type = xhci::trb_type;
  // A transfer event for a slot that does not exist, for an endpoint with no TD, and a
  // pointer outside any ring; a completion for no command; an unknown type.
  f.dev.inject({0x1000, 0, ctl::type(trb_type::transfer_event) | ctl::slot(30) | ctl::endpoint(4)});
  f.dev.inject(
      {0x1000, 0, ctl::type(trb_type::transfer_event) | ctl::slot(f.slot) | ctl::endpoint(4)});
  f.dev.inject({0x2000, 1u << 24, ctl::type(trb_type::command_completion)});
  f.dev.inject({0, 0, ctl::type(40)});
  f.drv.poll();
  CHECK_EQ(f.drv.stats().stray_events, 3u);
  CHECK_EQ(f.drv.stats().unknown_events, 1u);
  // A forged event for a running TD's endpoint but a pointer outside the TD.
  io::completion<std::size_t> o{std::unexpected(io::error::closed), {}};
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(transfer_task(f.drv, f.in, f.pool.try_acquire(), {}, o), &hook);
  f.spin(5);
  f.dev.inject({0x10, std::uint32_t{xhci::cc::success} << 24,
                ctl::type(trb_type::transfer_event) | ctl::slot(f.slot) | ctl::endpoint(5)});
  // And one inside its ring, eight TRBs past the TD, claiming a stall.
  f.dev.inject({f.dev.dequeue(f.slot, 5) + 8 * 16, std::uint32_t{xhci::cc::stall} << 24,
                ctl::type(trb_type::transfer_event) | ctl::slot(f.slot) | ctl::endpoint(5)});
  f.drv.poll();
  CHECK(!hook.done);
  CHECK_EQ(f.drv.stats().stray_events, 5u);
  CHECK_EQ(f.drv.stats().stalls, 0u);
  f.fn.to_host.push_back(usb::testing::bytes(100, std::byte{4}));
  f.spin(20);
  REQUIRE(hook.done);
  CHECK(o.status.has_value());
}

TEST_CASE("xhci: an extra success event after a short packet is not a second completion") {
  sim_xhci::options mo;
  pipes f(usb::speed::high, mo);
  f.dev.trailing_success = true;
  std::vector<std::byte> store(256 * 1024);
  const auto base = reinterpret_cast<std::uintptr_t>(store.data());
  const std::size_t line = 0x10000 - (base & 0xffff);
  // Two TRBs: the short packet in the first, the trailing success on the second.
  lease l = lease::borrow(std::span(store).subspan(line - 1024, 4096));
  f.fn.to_host.push_back(usb::testing::bytes(700, std::byte{3}));
  auto r = f.transfer(f.in, std::move(l));
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 700u);
  f.dev.trailing_success = false;
  f.still_works();
  CHECK(f.drv.stats().stray_events >= 1);
}

TEST_CASE("xhci: the event ring wraps") {
  pipes f;
  // Each round trip is a few events; well past 256.
  for (int i = 0; i < 200; ++i) {
    REQUIRE(f.transfer(f.out, f.data(50, static_cast<std::uint8_t>(i))).status.has_value());
    f.fn.to_host.push_back(usb::testing::bytes(50, std::byte{1}));
    REQUIRE(f.transfer(f.in, f.pool.try_acquire()).status.has_value());
  }
  CHECK(f.dev.events_posted > 256);
}

// --- commands and the controller ---------------------------------------------------------------

TEST_CASE("xhci: a failed Configure Endpoint fails the transfer and the next one tries again") {
  pipes f;
  f.dev.fail_next[xhci::trb_type::configure_endpoint] = xhci::cc::bandwidth;
  usb::pipe other = f.in;
  other.max_packet = 64; // a change: configured again
  REQUIRE(request(f, f.d.ep0, usb::set_interface(1, 1), f.pool.try_acquire()).status);
  auto r = f.transfer(other, f.pool.try_acquire());
  REQUIRE(!r.status);
  CHECK(r.status.error() == io::error::no_buffer_space);
  f.fn.to_host.push_back(usb::testing::bytes(60, std::byte{1}));
  auto again = f.transfer(other, f.pool.try_acquire());
  REQUIRE(again.status.has_value());
}

TEST_CASE("xhci: a failed Enable Slot or Address Device fails the enumeration") {
  for (std::uint8_t type : {xhci::trb_type::enable_slot, xhci::trb_type::address_device}) {
    fixture f;
    REQUIRE(f.ok);
    ecm_model fn(ecm_at(usb::speed::high));
    make_speed(fn, usb::speed::high);
    f.dev.attach(usb2_port, &fn);
    f.dev.fail_next[type] =
        type == xhci::trb_type::enable_slot ? xhci::cc::no_slots : xhci::cc::transaction;
    usb::device d;
    CHECK(!enumerate_on(f, usb2_port, 1, d).has_value());
    // The next reset tries again and works.
    REQUIRE(enumerate_on(f, usb2_port, 1, d).has_value());
    CHECK_EQ(f.dev.slots_in_use(), 1u);
  }
}

TEST_CASE("xhci: a command that never completes halts the controller and fails everything") {
  pipes f;
  io::completion<std::size_t> o{std::unexpected(io::error::closed), {}};
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(transfer_task(f.drv, f.in, f.pool.try_acquire(), {}, o), &hook);
  f.spin(5);
  f.dev.hang_commands = true;
  // A configuration change needs a command (the endpoint goes stale).
  io::completion<std::size_t> c{std::unexpected(io::error::closed), {}};
  struct hook2_t : detached_hook {
    bool done = false;
  } hook2;
  hook2.on_done = [](detached_hook* h) noexcept { static_cast<hook2_t*>(h)->done = true; };
  usb::pipe other = f.out;
  other.max_packet = 64;
  start_detached(transfer_task(f.drv, other, f.data(10), {}, c), &hook2);
  for (int i = 0; i < 100'000 && !hook2.done; ++i)
    f.drv.poll(); // 5 s of the ticking clock
  REQUIRE(hook.done);
  REQUIRE(hook2.done);
  CHECK(!o.status && o.status.error() == io::error::closed);
  CHECK(!c.status && c.status.error() == io::error::closed);
  CHECK_EQ(f.drv.stats().command_timeouts, 1u);
  CHECK(!f.drv.ready());
  CHECK(!f.dev.running());
  CHECK_EQ(f.dma.live(), 0);
  // A transfer after the failure completes with closed at once.
  auto late = f.transfer(f.in, f.pool.try_acquire());
  CHECK(!late.status && late.status.error() == io::error::closed);
}

TEST_CASE("xhci: a host system error halts the controller and fails everything") {
  pipes f;
  io::completion<std::size_t> o{std::unexpected(io::error::closed), {}};
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(transfer_task(f.drv, f.in, f.pool.try_acquire(), {}, o), &hook);
  f.spin(5);
  f.dev.host_error();
  f.drv.poll();
  REQUIRE(hook.done);
  CHECK(!o.status && o.status.error() == io::error::closed);
  CHECK_EQ(f.drv.stats().host_errors, 1u);
  CHECK_EQ(f.dma.live(), 0);
  // init brings it back.
  f.init();
  REQUIRE(f.ok);
  CHECK(f.drv.ready());
}

TEST_CASE("xhci: shutdown with transfers in flight completes them with closed") {
  pipes f;
  io::completion<std::size_t> o{std::unexpected(io::error::closed), {}};
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(transfer_task(f.drv, f.in, f.pool.try_acquire(), {}, o), &hook);
  f.spin(5);
  f.drv.shutdown();
  REQUIRE(hook.done);
  CHECK(!o.status && o.status.error() == io::error::closed);
  CHECK_EQ(f.dma.live(), 0);
  CHECK(!f.dev.running());
}

TEST_CASE("xhci: a buffer the domain refuses fails the transfer, and the next one works") {
  pipes f;
  f.dma.capacity = 0;
  auto r = f.transfer(f.out, f.data(100));
  REQUIRE(!r.status);
  CHECK(r.status.error() == io::error::no_buffer_space);
  CHECK_EQ(f.drv.stats().dma_map_failures, 1u);
  f.dma.capacity = -1;
  f.still_works();
}

TEST_CASE("xhci: bad pipes and requests are refused before they reach a ring") {
  pipes f;
  usb::pipe iso = f.in;
  iso.type = usb::transfer_type::isochronous;
  auto r = f.transfer(iso, f.pool.try_acquire());
  CHECK(!r.status && r.status.error() == io::error::invalid_argument);
  usb::pipe big = f.in;
  big.max_packet = 2048;
  r = f.transfer(big, f.pool.try_acquire());
  CHECK(!r.status && r.status.error() == io::error::invalid_argument);
  // A transfer to an address nothing has.
  usb::pipe none = f.in;
  none.address = 9;
  r = f.transfer(none, f.pool.try_acquire());
  CHECK(!r.status && r.status.error() == io::error::not_connected);
  // SET_ADDRESS to an addressed device.
  auto s = request(f, f.d.ep0, usb::set_address(5), f.pool.try_acquire());
  CHECK(!s.status && s.status.error() == io::error::invalid_argument);
  f.still_works();
}

TEST_CASE("xhci: a device that goes away mid-transfer completes it with not_connected") {
  pipes f;
  io::completion<std::size_t> o{std::unexpected(io::error::closed), {}};
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(transfer_task(f.drv, f.in, f.pool.try_acquire(), {}, o), &hook);
  f.spin(5);
  f.dev.detach(f.port);
  f.spin(20);
  REQUIRE(hook.done);
  CHECK(!o.status && o.status.error() == io::error::not_connected);
  CHECK_EQ(f.dev.slots_in_use(), 0u);
  CHECK_EQ(f.dma.live(), 1);
}

} // namespace
