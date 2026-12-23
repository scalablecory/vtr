// Memory the controller may still write to: a controller that does not halt keeps the
// buffers, rings and contexts it was given, and gets them back out of its hands only when it
// has halted; a Disable Slot or Stop Endpoint that failed is no proof that DMA stopped. The
// model goes on moving data while `halt_sticks`, so its late writes are real, and host_dma
// counts one to memory that is no longer mapped as a fault.
#include "fixture.hpp"

#include <cstring>
#include <new>

using namespace xt;

namespace {

// A bulk IN with no data to read yet: on its ring, its buffer mapped.
struct waiting_read : detached_hook {
  waiting_read(pipes& f, io::cancel_token t = {}) {
    on_done = [](detached_hook* h) noexcept { static_cast<waiting_read*>(h)->done = true; };
    lease buffer = f.pool.try_acquire();
    storage = buffer.storage();
    start_detached(transfer_task(f.drv, f.in, std::move(buffer), t, out), this);
    f.spin(10);
    REQUIRE(!done);
    REQUIRE(f.dma.live() == 2); // the driver's memory and the buffer
  }
  bool closed() const { return done && !out.status && out.status.error() == io::error::closed; }
  io::completion<std::size_t> out{std::unexpected(io::error::timed_out), {}};
  const std::byte* storage = nullptr;
  bool done = false;
};

// What makes the driver halt a controller that then does not halt.
enum class cause : std::uint8_t { shutdown, host_error, command_limit };
void wedge(pipes& f, cause why, const bool& completed) {
  f.dev.halt_sticks = true;
  if (why == cause::shutdown) {
    f.drv.shutdown();
  } else if (why == cause::host_error) {
    f.dev.host_error();
    f.drv.poll();
  } else {
    f.dev.hang_commands = true;
    f.drv.set_port_reset(f.port, true); // Disable Slot, never answered
    f.drv.poll();
    CHECK(f.drv.next_due() < time::instant::max());
    for (int i = 0; i < 100'000 && !completed; ++i)
      f.drv.poll(); // the clock ticks at each look: the command limit passes
  }
  CHECK(f.drv.wedged());
  CHECK(!f.drv.ready());
  CHECK_EQ(f.drv.stats().halt_timeouts, 1u);
}

TEST_CASE("xhci: a controller that does not halt keeps the buffer until it has halted") {
  for (const cause why : {cause::shutdown, cause::host_error, cause::command_limit}) {
    pipes f;
    const std::size_t free = f.pool.available();
    waiting_read r(f);
    wedge(f, why, r.done);
    // Completed, and without its buffer.
    REQUIRE(r.closed());
    CHECK(r.out.buffer.empty());
    CHECK_EQ(f.pool.available(), free - 1);
    CHECK_EQ(f.dma.live(), 2);
    // Its device context is still where the controller looks it up.
    const std::byte* entry = f.dma.reach(f.dev.dcbaap() + 8 * f.slot, 8, false);
    REQUIRE(entry != nullptr);
    std::uint64_t context = 0;
    std::memcpy(&context, entry, sizeof(context));
    CHECK(context != 0);
    // The controller writes the data, a device context and an event after all: into memory
    // that is still its own (the fixture checks that no access was refused).
    if (why != cause::command_limit) {
      f.fn.to_host.push_back(usb::testing::bytes(100, std::byte{0x5a}));
      f.dev.step();
      CHECK_EQ(std::to_integer<unsigned>(r.storage[0]), 0x5au);
    }
    f.dev.halt_sticks = false; // the pool goes: the fixture's shutdown must get it back
  }
}

TEST_CASE("xhci: a wedged controller is looked at again, and works once it has halted") {
  for (const cause why : {cause::shutdown, cause::host_error, cause::command_limit}) {
    pipes f;
    const std::size_t free = f.pool.available();
    waiting_read r(f);
    wedge(f, why, r.done);
    // Looking again changes nothing while it runs; init() refuses.
    f.drv.poll();
    CHECK(f.drv.wedged());
    CHECK(f.drv.next_due() <= f.tick.t + xhci::wedged_recheck + time::milliseconds(1));
    f.init();
    CHECK(!f.ok);
    CHECK(f.err == xhci::init_error::halt_timeout);
    CHECK_EQ(f.dma.live(), 2);
    // Halted: poll() finds it by itself and gives everything back.
    f.dev.halt_sticks = f.dev.hang_commands = false;
    CHECK(f.drv.poll());
    CHECK(!f.drv.wedged());
    CHECK(f.drv.next_due() == time::instant::max());
    CHECK_EQ(f.pool.available(), free);
    CHECK_EQ(f.dma.live(), 0);
    // And without a restart of anything else, the controller and its devices come back.
    f.init();
    REQUIRE(f.ok);
    f.fn.to_host.clear();
    f.connect();
    f.still_works();
  }
}

TEST_CASE("xhci: a transfer submitted while the controller is wedged keeps its buffer") {
  pipes f;
  waiting_read r(f);
  f.dev.halt_sticks = true;
  f.drv.shutdown();
  REQUIRE(f.drv.wedged());
  const std::size_t free = f.pool.available();
  auto c = f.transfer(f.out, f.data(100));
  REQUIRE(!c.status);
  CHECK(c.status.error() == io::error::closed);
  CHECK_EQ(c.buffer.size(), 100u);
  c.buffer = {};
  CHECK_EQ(f.pool.available(), free);
  f.dev.halt_sticks = false;
}

TEST_CASE("xhci: init gives a wedged controller back itself when it has halted meanwhile") {
  pipes f;
  const std::size_t free = f.pool.available();
  waiting_read r(f);
  f.dev.halt_sticks = true;
  f.drv.shutdown();
  REQUIRE(f.drv.wedged());
  f.dev.halt_sticks = false;
  f.init();
  REQUIRE(f.ok);
  CHECK_EQ(f.pool.available(), free);
  CHECK_EQ(f.dma.live(), 1);
  f.connect();
  f.still_works();
}

// Lets the controller halt the first time somebody asks for the time.
struct releasing_clock {
  sim_xhci* dev;
  ticking_clock tick;
  time::instant now() noexcept {
    dev->halt_sticks = false;
    return tick.now();
  }
};

TEST_CASE("xhci: init on a wedged driver refuses before it touches the controller") {
  // One that halts right after the driver looked must not get a second mapping, or its
  // rings cleared, while the buffers are still out.
  pipes f;
  waiting_read r(f);
  f.dev.halt_sticks = true;
  f.drv.shutdown();
  REQUIRE(f.drv.wedged());
  releasing_clock clock{&f.dev, {}};
  const auto refused = f.drv.init(f.dev.bus(), sim_xhci::window, f.dma, time::clock_ref(clock));
  REQUIRE(!refused);
  CHECK(refused.error() == xhci::init_error::halt_timeout);
  CHECK(f.dev.halt_sticks); // it did not get as far as a wait
  f.dev.halt_sticks = false;
}

TEST_CASE("xhci: a failed Disable Slot halts the controller before the buffer goes back") {
  for (const std::uint8_t code :
       {xhci::cc::trb, xhci::cc::resource, xhci::cc::parameter, xhci::cc::context_state,
        xhci::cc::command_aborted, xhci::cc::invalid}) {
    pipes f;
    const std::size_t free = f.pool.available();
    waiting_read r(f);
    f.dev.fail_next[xhci::trb_type::disable_slot] = code;
    f.drv.set_port_reset(f.port, true);
    f.spin(5);
    REQUIRE(r.closed());
    CHECK(!f.drv.ready());
    CHECK(!f.dev.running());
    CHECK(!f.drv.wedged());
    CHECK_EQ(f.drv.stats().command_failures, 1u);
    CHECK_EQ(f.drv.stats().slots_disabled, 0u);
    CHECK_EQ(f.dma.live(), 0);
    r.out.buffer = {};
    CHECK_EQ(f.pool.available(), free);
    f.init();
    REQUIRE(f.ok);
    f.connect();
    f.still_works();
  }
}

TEST_CASE("xhci: a failed Disable Slot on a controller that does not halt keeps the buffer") {
  pipes f;
  waiting_read r(f);
  f.dev.halt_sticks = true;
  f.dev.fail_next[xhci::trb_type::disable_slot] = xhci::cc::trb;
  f.drv.set_port_reset(f.port, true);
  f.drv.poll();
  f.drv.poll();
  REQUIRE(r.closed());
  CHECK(r.out.buffer.empty());
  CHECK(f.drv.wedged());
  CHECK_EQ(f.dma.live(), 2);
  f.dev.halt_sticks = false;
}

TEST_CASE("xhci: a transfer waiting when an event halts the controller is not started") {
  pipes f;
  f.dev.fail_next[xhci::trb_type::disable_slot] = xhci::cc::trb;
  f.drv.set_port_reset(f.port, true);
  f.drv.poll(); // Disable Slot goes out; the next poll reads that it failed
  io::completion<std::size_t> out{std::unexpected(io::error::timed_out), {}};
  start_detached(transfer_task(f.drv, f.out, f.data(100), {}, out));
  f.drv.poll();
  CHECK(!f.drv.ready());
  f.drv.poll();
  REQUIRE(!out.status);
  CHECK(out.status.error() == io::error::closed); // not looked up on a dead controller
  CHECK_EQ(out.buffer.size(), 100u);
}

TEST_CASE("xhci: Slot Not Enabled for a Disable Slot releases the slot, nothing else") {
  pipes f;
  waiting_read r(f);
  f.dev.fail_next[xhci::trb_type::disable_slot] = xhci::cc::slot_not_enabled;
  f.drv.set_port_reset(f.port, true);
  f.drv.poll();
  f.drv.poll();
  REQUIRE(r.done);
  CHECK(!r.out.status && r.out.status.error() == io::error::not_connected);
  CHECK(!r.out.buffer.empty());
  CHECK(f.drv.ready());
  CHECK_EQ(f.drv.stats().slots_disabled, 1u);
  CHECK_EQ(f.dma.live(), 1);
}

TEST_CASE("xhci: a failed Stop Endpoint halts the controller before the buffer goes back") {
  // Context State with an endpoint that says Running is no proof either.
  for (const std::uint8_t code : {xhci::cc::trb, xhci::cc::resource, xhci::cc::context_state}) {
    pipes f;
    io::cancel_source src;
    waiting_read r(f, src.token());
    f.dev.halt_sticks = true;
    f.dev.fail_next[xhci::trb_type::stop_endpoint] = code;
    src.request_cancel();
    f.drv.poll();
    f.drv.poll();
    REQUIRE(r.closed());
    CHECK(r.out.buffer.empty());
    CHECK(f.drv.wedged());
    CHECK_EQ(f.dma.live(), 2);
    f.dev.halt_sticks = false;
  }
}

TEST_CASE("xhci: a Stop Endpoint for an endpoint that is not there completes the cancel") {
  for (const std::uint8_t code : {xhci::cc::slot_not_enabled, xhci::cc::endpoint_not_enabled}) {
    pipes f;
    io::cancel_source src;
    waiting_read r(f, src.token());
    f.dev.fail_next[xhci::trb_type::stop_endpoint] = code;
    src.request_cancel();
    f.spin(20);
    REQUIRE(r.done);
    CHECK(!r.out.status && r.out.status.error() == io::error::canceled);
    CHECK(!r.out.buffer.empty());
    CHECK(f.drv.ready());
  }
}

// A driver whose storage outlives it, as a composition's static one does, with a control
// read on its ring that the controller has not started.
struct control_read : usb::transfer {
  int done = 0;
};
alignas(driver) std::byte driver_room[sizeof(driver)];

TEST_CASE("xhci: destroying a wedged driver leaks the buffer, and a new one refuses") {
  for (const bool noticed : {true, false}) {
    host_dma dma;
    sim_xhci dev(dma);
    ticking_clock tick;
    ecm_model fn(ecm_at(usb::speed::high));
    make_speed(fn, usb::speed::high);
    dev.attach(usb2_port, &fn);
    std::vector<std::byte> room(4096);
    int released = 0;
    auto* old = new (driver_room) driver;
    REQUIRE(old->init(dev.bus(), sim_xhci::window, dma, time::clock_ref(tick)).has_value());
    old->set_port_reset(usb2_port, true);
    dev.step();
    old->poll();
    usb::pipe ep0 = usb::control_pipe(0, 64, usb::speed::high);
    control_read c;
    c.p = &ep0;
    c.setup = usb::get_descriptor(usb::descriptor::device, 0, 18);
    c.buffer = lease(
        room.data(), static_cast<std::uint32_t>(room.size()),
        [](void* n, std::byte*) noexcept { ++*static_cast<int*>(n); }, &released);
    c.on_complete = [](usb::transfer& t) noexcept { ++static_cast<control_read&>(t).done; };
    old->submit(c);
    for (int i = 0; i < 10; ++i)
      old->poll(); // the slot and the TD; the model moves data only in step()
    REQUIRE(dma.live() == 2);
    dev.halt_sticks = true;
    if (noticed) {
      old->shutdown();
      CHECK(old->wedged());
    }
    old->~driver();
    CHECK_EQ(c.done, 1);
    CHECK(!c.status && c.status.error() == io::error::closed);
    CHECK(c.buffer.empty());
    CHECK_EQ(released, 0);
    CHECK_EQ(dma.live(), 2);
    // The late write lands where nobody was given the memory.
    dev.step();
    CHECK_EQ(std::to_integer<unsigned>(room[0]), 18u);
    CHECK_EQ(dev.faults, 0u);
    driver next;
    const auto refused = next.init(dev.bus(), sim_xhci::window, dma, time::clock_ref(tick));
    REQUIRE(!refused);
    CHECK(refused.error() == xhci::init_error::halt_timeout);
    CHECK_EQ(dma.live(), 2); // it mapped nothing
    dev.halt_sticks = false;
    CHECK(next.init(dev.bus(), sim_xhci::window, dma, time::clock_ref(tick)).has_value());
    CHECK(next.ready());
    CHECK_EQ(released, 0);
    CHECK(dev.violations.empty());
  }
}

} // namespace
