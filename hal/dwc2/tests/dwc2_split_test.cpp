// dwc2::host<splits<Bus>, Dma> against the register model with a high-speed hub on the root
// port and full- and low-speed functions behind it, each reached through the hub's transaction
// translator (sim_tt.hpp): enumeration, the CDC-ECM and boot keyboard drivers, hubs behind
// hubs, a TT that is slow, busy or silent, lost transactions, interrupt packets fetched too
// late, stalls, cancellation and port loss at each point of a split. One turn of the loop is
// one microframe of virtual time. Every fixture checks on destruction that the model saw no
// broken rule and that every mapping was given back.
#include "sim_dwc2.hpp"

#include <vtr/coro/detached.hpp>
#include <vtr/dwc2/splits.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/cdc_ecm.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/hid_keyboard.hpp>
#include <vtr/usb/hub.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>

#include <cstring>
#include <string>

using namespace vtr;
using dwc2::testing::host_dma;
using dwc2::testing::sim_dwc2;
using usb::testing::ecm_model;
using usb::testing::hub_model;
using usb::testing::keyboard_model;

namespace {

using driver = dwc2::host<dwc2::splits<sim_dwc2::space::bus_type>, host_dma>;
using hub_driver = usb::hub_device<driver, exec::executor, buffer_pool>;
using ecm = usb::cdc::ecm_device<driver, exec::executor, 8>;
using keyboard = usb::hid::keyboard<driver, exec::executor>;

constexpr auto microframe = time::microseconds(125);
constexpr std::uint8_t ecm_port = 2, keyboard_port = 3;

void make_high_speed(hub_model& hub) {
  hub.speed = usb::speed::high;
  hub.device_descriptor[6] = std::byte{1}; // bDeviceProtocol: one TT (11.23.1)
}

// A transfer whose end the test looks at.
struct waiter : usb::transfer {
  bool done = false;
  static void mark(usb::transfer& t) noexcept { static_cast<waiter&>(t).done = true; }
  waiter(usb::pipe& pipe_, lease held) {
    p = &pipe_;
    buffer = std::move(held);
    on_complete = &mark;
    token = stop.token();
  }
  io::cancel_source stop;
  void cancel() { stop.request_cancel(); }
  [[nodiscard]] io::error error() const { return status ? io::error{} : status.error(); }
};

struct fixture {
  explicit fixture(usb::speed keyboard_speed = usb::speed::low)
      : dev(dma), kbd(keyboard_speed), hd(drv, ex, pool) {
    make_high_speed(hub);
    hub.plug(ecm_port, &fn);
    hub.plug(keyboard_port, &kbd);
    dev.attach(&hub);
    REQUIRE(drv.init(dev.bus(), dma).has_value());
    io::result<void> r = std::unexpected(io::error::closed);
    REQUIRE(run(bring_up(*this, r)));
    REQUIRE(r.has_value());
  }
  ~fixture() {
    drv.shutdown();
    for (const char* v : dev.violations)
      std::fprintf(stderr, "  driver broke a device rule: %s\n", v);
    CHECK(dev.violations.empty());
    CHECK_EQ(dev.s.faults(), 0u);
    CHECK_EQ(dev.toggle_mismatches, 0u);
    CHECK_EQ(dma.mismatched, 0);
    CHECK_EQ(dma.live, 0);
  }
  fixture(const fixture&) = delete;
  fixture& operator=(const fixture&) = delete;

  static task<void> bring_up(fixture& f, io::result<void>& out) {
    auto s = co_await usb::reset_root_port(f.drv, f.ex, {});
    if (!s) {
      out = std::unexpected(s.error());
      co_return;
    }
    lease scratch = f.pool.try_acquire();
    out = co_await usb::enumerate(f.drv, f.ex, *s, 1, scratch, f.hub_d, {});
    scratch.reset();
    if (out)
      out = co_await f.hd.start(f.hub_d, {});
  }
  static task<void> plug_in(fixture& f, hub_driver& at, std::uint8_t port, std::uint8_t address,
                            usb::device& into, io::result<void>& out) {
    lease scratch = f.pool.try_acquire();
    out = co_await at.enumerate_port(port, address, scratch, into, {});
  }
  io::result<void> enumerate(std::uint8_t port, std::uint8_t address, usb::device& into) {
    io::result<void> r = std::unexpected(io::error::closed);
    if (!run(plug_in(*this, hd, port, address, into, r)))
      return std::unexpected(io::error::timed_out);
    return r;
  }

  // One microframe: what the core does, then the driver unless it is `deaf`, then the tasks.
  void turn() {
    world.wait(world.now() + microframe);
    dev.step();
    if (deaf > 0)
      --deaf;
    else
      drv.poll();
    ex.fire_timers();
    while (ex.run_ready(64) > 0) {
    }
  }
  void turns(unsigned count) {
    for (unsigned i = 0; i < count; ++i)
      turn();
  }
  bool run(task<void> t, unsigned limit = 80'000) { // 10 s
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    for (unsigned i = 0; i < limit && !hook.done; ++i)
      turn();
    return hook.done;
  }
  // Submits `t` and runs until it ends; false if that takes more than `limit` microframes.
  bool finish(waiter& t, unsigned limit = 8'000) {
    drv.submit(t);
    return settle(t, limit);
  }
  bool settle(waiter& t, unsigned limit = 8'000) {
    for (unsigned i = 0; i < limit && !t.done; ++i)
      turn();
    return t.done;
  }
  lease filled(std::uint32_t bytes) {
    lease held = pool.try_acquire();
    auto out = held.append(bytes);
    for (std::uint32_t i = 0; i < bytes; ++i)
      out[i] = static_cast<std::byte>(i * 7 + 1);
    return held;
  }

  host_dma dma;
  sim_dwc2 dev;
  hub_model hub;
  ecm_model fn;
  keyboard_model kbd;
  driver drv;
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  fixed_buffer_pool<2048, 16> pool;
  hub_driver hd;
  usb::device hub_d, plugged;
  unsigned deaf = 0; // turns the driver sleeps through
};

// The ECM function's bulk pipes, its data interface on as ecm_device::start leaves it.
struct bulk_fixture : fixture {
  bulk_fixture() {
    REQUIRE(enumerate(ecm_port, 5, plugged).has_value());
    fn.configuration = 2;
    fn.alternates[1] = 1;
  }
  usb::pipe in{5, 2, usb::direction::in, usb::transfer_type::bulk, 64, 0, usb::speed::full};
  usb::pipe out{5, 2, usb::direction::out, usb::transfer_type::bulk, 64, 0, usb::speed::full};
};

// The keyboard's interrupt pipe.
struct keys_fixture : fixture {
  explicit keys_fixture(usb::speed s = usb::speed::low) : fixture(s) {
    REQUIRE(enumerate(keyboard_port, 6, plugged).has_value());
    kbd.configuration = 1;
    in = usb::pipe{6, 1, usb::direction::in, usb::transfer_type::interrupt, 8, 10, s};
  }
  usb::pipe in{};
  // Room for one report: a read asks for all the packets its lease has room for. A test has
  // one read under way at a time.
  lease report() { return lease::borrow(std::span<std::byte>(bytes_)); }

private:
  alignas(64) std::byte bytes_[8]{};
};

// --- devices behind a TT -----------------------------------------------------------------------

TEST_CASE("dwc2 splits: full- and low-speed devices behind a high-speed hub are enumerated") {
  fixture f;
  usb::device net, keys;
  REQUIRE(f.enumerate(ecm_port, 5, net).has_value());
  REQUIRE(f.enumerate(keyboard_port, 6, keys).has_value());
  CHECK_EQ(net.descriptor.vendor, 0x0525);
  CHECK_EQ(keys.descriptor.vendor, 0x0627);
  CHECK(keys.speed == usb::speed::low);
  CHECK_EQ(f.fn.address, 5);
  CHECK_EQ(f.kbd.address, 6);
  CHECK(f.dev.tt.starts > 0);
  CHECK(f.drv.split_counts().packets > 0);
}

TEST_CASE("dwc2 splits: a high-speed device behind the hub is spoken to without them") {
  fixture f;
  f.fn.speed = usb::speed::high;
  REQUIRE(f.enumerate(ecm_port, 5, f.plugged).has_value());
  CHECK_EQ(f.plugged.descriptor.vendor, 0x0525);
  CHECK_EQ(f.dev.tt.starts, 0u);
}

TEST_CASE("dwc2 splits: a device behind a full-speed hub goes through the TT above that hub") {
  fixture f;
  hub_model inner;
  inner.plug(1, &f.kbd);
  f.hub.plug(keyboard_port, &inner);
  usb::device inner_d;
  REQUIRE(f.enumerate(keyboard_port, 2, inner_d).has_value());
  hub_driver below(f.drv, f.ex, f.pool);
  io::result<void> r = std::unexpected(io::error::closed);
  struct tasks {
    static task<void> start(hub_driver& h, usb::device& d, io::result<void>& out) {
      out = co_await h.start(d, {});
    }
  };
  REQUIRE(f.run(tasks::start(below, inner_d, r)));
  REQUIRE(r.has_value());
  REQUIRE(f.run(fixture::plug_in(f, below, 1, 3, f.plugged, r)));
  REQUIRE(r.has_value());
  CHECK_EQ(f.kbd.address, 3);
  CHECK_EQ(f.plugged.descriptor.vendor, 0x0627);
}

TEST_CASE("dwc2 splits: a device on the root port after a hub was there is spoken to whole") {
  fixture f;
  REQUIRE(f.enumerate(ecm_port, 5, f.plugged).has_value());
  f.dev.detach();
  f.turns(2);
  const auto before = f.dev.tt.starts;
  f.dev.attach(&f.kbd);
  struct tasks {
    static task<void> direct(fixture& f, io::result<void>& out) {
      auto s = co_await usb::reset_root_port(f.drv, f.ex, {});
      lease scratch = f.pool.try_acquire();
      if (s)
        out = co_await usb::enumerate(f.drv, f.ex, *s, 5, scratch, f.plugged, {});
    }
  };
  io::result<void> r = std::unexpected(io::error::closed);
  REQUIRE(f.run(tasks::direct(f, r)));
  REQUIRE(r.has_value());
  CHECK_EQ(f.dev.tt.starts, before);
}

TEST_CASE("dwc2 splits: an address used again behind another hub port follows its device") {
  fixture f;
  REQUIRE(f.enumerate(ecm_port, 5, f.plugged).has_value());
  REQUIRE(f.hub.find(5) == &f.fn);
  f.hub.unplug(ecm_port);
  REQUIRE(f.enumerate(keyboard_port, 5, f.plugged).has_value());
  CHECK_EQ(f.plugged.descriptor.vendor, 0x0627);
}

task<void> start_ecm(fixture& f, ecm& e, io::result<void>& out) {
  lease buf = f.pool.try_acquire();
  std::optional<usb::cdc::ecm_function> found;
  for (std::uint8_t i = 0; i < f.plugged.descriptor.configurations && !found; ++i)
    if (co_await usb::read_configuration(f.drv, f.ex, f.plugged, i, buf, {}))
      found = usb::cdc::find_ecm(buf.bytes());
  if (!found)
    co_return;
  out = co_await e.start(f.plugged, *found, std::move(buf), {});
}

task<void> receive_frame(ecm& e, lease buffer, io::completion<std::size_t>& out) {
  out = co_await e.receive(std::move(buffer), {});
}

TEST_CASE("dwc2 splits: ECM frames of every shape cross the TT both ways") {
  fixture f;
  REQUIRE(f.enumerate(ecm_port, 5, f.plugged).has_value());
  ecm e(f.drv, f.ex);
  io::result<void> up = std::unexpected(io::error::closed);
  REQUIRE(f.run(start_ecm(f, e, up)));
  REQUIRE(up.has_value());
  for (const std::uint32_t size : {60u, 64u, 65u, 128u, 1000u, 1514u}) {
    lease held = f.filled(size);
    const usb::testing::bytes frame(held.bytes().begin(), held.bytes().end());
    f.fn.from_host.clear();
    REQUIRE(e.try_transmit(std::move(held)).has_value());
    f.turns(400);
    REQUIRE(f.fn.from_host.size() == 1u);
    CHECK(f.fn.from_host[0] == frame);
    f.fn.to_host.push_back(frame);
    io::completion<std::size_t> got{std::unexpected(io::error::closed), {}};
    REQUIRE(f.run(receive_frame(e, f.pool.try_acquire(), got)));
    REQUIRE(got.status.has_value());
    REQUIRE(got.buffer.size() == frame.size());
    CHECK(std::memcmp(got.buffer.bytes().data(), frame.data(), frame.size()) == 0);
  }
}

task<void> start_keyboard(fixture& f, keyboard& k, io::result<void>& out) {
  lease buf = f.pool.try_acquire();
  if (!co_await usb::read_configuration(f.drv, f.ex, f.plugged, 0, buf, {}))
    co_return;
  const auto found = usb::hid::find_keyboard(buf.bytes());
  if (!found)
    co_return;
  out = co_await k.start(f.plugged, *found, std::move(buf), {});
}

TEST_CASE("dwc2 splits: a boot keyboard types through the TT at low and at full speed") {
  for (const auto speed : {usb::speed::low, usb::speed::full}) {
    fixture f(speed);
    REQUIRE(f.enumerate(keyboard_port, 6, f.plugged).has_value());
    keyboard k(f.drv, f.ex);
    io::result<void> up = std::unexpected(io::error::closed);
    REQUIRE(f.run(start_keyboard(f, k, up)));
    REQUIRE(up.has_value());
    io::cancel_source stop;
    start_detached(k.run(stop.token()), nullptr);
    std::string typed;
    for (std::uint8_t key = 0x04; key < 0x04 + 26; ++key) {
      f.kbd.type(key);
      f.turns(200);
      while (auto e = k.next())
        if (e->pressed && e->ascii != 0)
          typed.push_back(e->ascii);
    }
    CHECK_EQ(typed, std::string("abcdefghijklmnopqrstuvwxyz"));
    CHECK_EQ(k.stats().read_errors, 0u);
    CHECK_EQ(f.drv.split_counts().late, 0u);
    stop.request_cancel();
    f.turns(8);
    CHECK_EQ(f.drv.running(), 0u);
  }
}

// --- a TT that is slow, busy or silent ----------------------------------------------------------

TEST_CASE("dwc2 splits: a TT that needs time is asked again until the packet is through") {
  bulk_fixture f;
  f.dev.tt.slow = 9;
  waiter t(f.out, f.filled(200));
  REQUIRE(f.finish(t));
  REQUIRE(t.status.has_value());
  CHECK_EQ(*t.status, 200u);
  REQUIRE(f.fn.from_host.size() == 1u);
  CHECK_EQ(f.fn.from_host[0].size(), 200u);
  CHECK(f.drv.split_counts().nyets >= 4 * 4);
  CHECK(!f.out.toggle); // four packets
}

TEST_CASE("dwc2 splits: a TT with no free buffer is asked again until it has one") {
  bulk_fixture f;
  f.dev.tt.refuse_starts = 10;
  waiter t(f.out, f.filled(64 + 10));
  REQUIRE(f.finish(t));
  REQUIRE(t.status.has_value());
  CHECK_EQ(f.dev.tt.start_naks, 10u);
  CHECK_EQ(f.drv.split_counts().naks, 10u);
}

TEST_CASE(
    "dwc2 splits: a function with nothing to send is asked once a frame, not each microframe") {
  bulk_fixture f;
  waiter t(f.in, f.pool.try_acquire());
  f.drv.submit(t);
  f.turns(800); // 100 frames
  CHECK(!t.done);
  const auto asked = f.drv.split_counts().naks;
  CHECK(asked >= 90u);
  CHECK(asked <= 110u);
  f.fn.to_host.push_back(usb::testing::bytes(30, std::byte{9}));
  REQUIRE(f.settle(t));
  REQUIRE(t.status.has_value());
  CHECK_EQ(*t.status, 30u);
  // With nothing waiting, no start-of-frame interrupt is left on.
  f.turns(2);
  CHECK((f.dev.s.peek(dwc2::reg::gintmsk::offset) & dwc2::bits::gintsts_sof) == 0);
}

TEST_CASE("dwc2 splits: two devices share a TT with one buffer") {
  bulk_fixture f;
  REQUIRE(f.enumerate(keyboard_port, 6, f.plugged).has_value());
  f.dev.tt.slow = 5;
  waiter a(f.out, f.filled(640));
  lease room = f.pool.try_acquire();
  usb::pipe ep0 = f.plugged.ep0;
  waiter b(ep0, std::move(room));
  b.setup = usb::get_descriptor(usb::descriptor::device, 0, 18);
  f.drv.submit(a);
  f.drv.submit(b);
  REQUIRE(f.settle(a));
  REQUIRE(f.settle(b));
  REQUIRE(a.status.has_value());
  REQUIRE(b.status.has_value());
  CHECK_EQ(*b.status, 18u);
  CHECK(f.dev.tt.start_naks > 0u);
}

// --- transactions that get lost -----------------------------------------------------------------

TEST_CASE("dwc2 splits: a packet's lost transactions are tried three times") {
  for (const bool complete : {false, true}) {
    bulk_fixture f;
    auto& lost = complete ? f.dev.tt.lose_completes : f.dev.tt.lose_starts;
    lost = 2;
    waiter good(f.out, f.filled(100));
    REQUIRE(f.finish(good));
    REQUIRE(good.status.has_value());
    CHECK_EQ(f.drv.split_counts().retries, 2u);
    REQUIRE(f.fn.from_host.size() == 1u);
    CHECK_EQ(f.fn.from_host[0].size(), 100u);

    lost = 3;
    waiter bad(f.out, f.filled(100));
    REQUIRE(f.finish(bad));
    REQUIRE(!bad.status);
    CHECK(bad.error() == io::error::io_failure);
    CHECK_EQ(f.drv.stats().transaction_errors, 1u);
    CHECK_EQ(f.drv.split_counts().abandoned, complete ? 1u : 0u);
  }
}

TEST_CASE("dwc2 splits: losses on different packets do not add up") {
  bulk_fixture f;
  waiter t(f.out, f.filled(640));
  f.drv.submit(t);
  for (int i = 0; i < 6; ++i) {
    f.dev.tt.lose_completes = 2;
    f.turns(5);
  }
  f.dev.tt.lose_completes = 0;
  REQUIRE(f.settle(t));
  CHECK(t.status.has_value());
  CHECK(f.drv.split_counts().retries >= 6u);
}

TEST_CASE("dwc2 splits: a control request survives losses at every stage") {
  for (unsigned skip = 0; skip < 12; ++skip) {
    fixture f;
    REQUIRE(f.enumerate(keyboard_port, 6, f.plugged).has_value());
    usb::pipe ep0 = f.plugged.ep0;
    waiter t(ep0, f.pool.try_acquire());
    t.setup = usb::get_descriptor(usb::descriptor::device, 0, 18);
    f.drv.submit(t);
    f.turns(skip);
    (skip % 2 == 0 ? f.dev.tt.lose_starts : f.dev.tt.lose_completes) = 1;
    REQUIRE(f.settle(t));
    REQUIRE(t.status.has_value());
    CHECK_EQ(*t.status, 18u);
    CHECK_EQ(std::to_integer<int>(t.buffer.bytes()[8]), 0x27);
    CHECK_EQ(t.buffer.size(), 18u);
  }
}

TEST_CASE("dwc2 splits: a stalled endpoint is reported through the TT") {
  bulk_fixture f;
  f.fn.halted_in = f.fn.halted_out = true;
  waiter in(f.in, f.pool.try_acquire());
  waiter out(f.out, f.filled(10));
  REQUIRE(f.finish(in));
  REQUIRE(f.finish(out));
  REQUIRE(!in.status);
  REQUIRE(!out.status);
  CHECK(in.error() == io::error::unsupported);
  CHECK(out.error() == io::error::unsupported);
  CHECK_EQ(f.drv.stats().stalls, 2u);
}

// --- interrupt endpoints
// --------------------------------------------------------------------------

TEST_CASE("dwc2 splits: an interrupt read starts in any microframe and stays in its frame") {
  keys_fixture f;
  for (unsigned at = 0; at < 8; ++at) {
    while ((f.dev.microframe & 7) != at)
      f.turn();
    f.kbd.press(0, {static_cast<std::uint8_t>(4 + at)});
    waiter t(f.in, f.report());
    REQUIRE(f.finish(t, 24));
    REQUIRE(t.status.has_value());
    CHECK_EQ(*t.status, 8u);
    CHECK_EQ(std::to_integer<unsigned>(t.buffer.bytes()[2]), 4 + at);
  }
  CHECK_EQ(f.dev.tt.expired, 0u);
}

TEST_CASE("dwc2 splits: an interrupt endpoint with no report ends its read with timed_out") {
  keys_fixture f;
  waiter t(f.in, f.report());
  REQUIRE(f.finish(t, 24));
  REQUIRE(!t.status);
  CHECK(t.error() == io::error::timed_out);
  CHECK(!f.in.toggle);
}

TEST_CASE("dwc2 splits: a report fetched too late is lost, and the next one arrives") {
  keys_fixture f;
  for (std::uint8_t key = 4; key < 8; ++key)
    f.kbd.press(0, {key});
  waiter t(f.in, f.report());
  f.drv.submit(t);
  while (f.dev.tt.frames.empty())
    f.turn();
  f.deaf = 20;
  REQUIRE(f.settle(t, 200));
  // The first report went with the late answer. The next came with the data PID of a packet
  // the driver had not seen lost, and the one after that is in step again.
  REQUIRE(t.status.has_value());
  CHECK_EQ(std::to_integer<unsigned>(t.buffer.bytes()[2]), 6u);
  CHECK_EQ(f.drv.split_counts().late, 1u);
  CHECK_EQ(f.dev.repeats, 1u);
  waiter next(f.in, f.report());
  REQUIRE(f.finish(next, 24));
  REQUIRE(next.status.has_value());
  CHECK_EQ(std::to_integer<unsigned>(next.buffer.bytes()[2]), 7u);
}

TEST_CASE("dwc2 splits: a driver that is always too late gives an interrupt read up") {
  keys_fixture f;
  for (std::uint8_t key = 4; key < 20; ++key)
    f.kbd.press(0, {key});
  waiter t(f.in, f.report());
  f.drv.submit(t);
  for (int i = 0; i < 60 && !t.done; ++i) {
    f.deaf = 6;
    f.turns(7);
  }
  REQUIRE(t.done);
  REQUIRE(!t.status);
  CHECK(t.error() == io::error::io_failure);
  CHECK_EQ(f.drv.split_counts().late, 3u);
  CHECK_EQ(f.drv.stats().frame_overruns, 1u);
}

TEST_CASE("dwc2 splits: an interrupt read the TT never answers fails after three frames") {
  keys_fixture f;
  f.dev.tt.never = true;
  waiter t(f.in, f.report());
  REQUIRE(f.finish(t, 40));
  REQUIRE(!t.status);
  CHECK(t.error() == io::error::io_failure);
  CHECK_EQ(f.drv.split_counts().late, 3u);
}

TEST_CASE("dwc2 splits: a pipe a TT cannot carry is refused") {
  bulk_fixture f;
  usb::pipe big = f.in;
  big.max_packet = 128;
  waiter t(big, f.pool.try_acquire());
  REQUIRE(f.finish(t, 4));
  REQUIRE(!t.status);
  CHECK(t.error() == io::error::invalid_argument);
  usb::pipe odd = f.out;
  odd.max_packet = 10; // the second packet would start off a word
  waiter two(odd, f.filled(20));
  REQUIRE(f.finish(two, 4));
  CHECK(two.error() == io::error::invalid_argument);
  waiter one(odd, f.filled(6));
  REQUIRE(f.finish(one));
  CHECK(one.status.has_value());
  usb::pipe odd_in = f.in;
  odd_in.max_packet = 10; // a read of one packet, whatever room it has
  f.fn.to_host.push_back(usb::testing::bytes(30, std::byte{9}));
  waiter read(odd_in, f.pool.try_acquire());
  REQUIRE(f.finish(read));
  REQUIRE(read.status.has_value());
  CHECK_EQ(*read.status, 10u);
}

// --- cancellation and port loss ---------------------------------------------------------------

TEST_CASE("dwc2 splits: a transfer is canceled at any point of a split, and the TT is left free") {
  for (unsigned at = 0; at < 24; ++at) {
    bulk_fixture f;
    f.dev.tt.slow = 6;
    waiter t(f.out, f.filled(1000));
    f.drv.submit(t);
    f.turns(at);
    t.cancel();
    REQUIRE(f.settle(t, 12));
    REQUIRE(!t.status);
    CHECK(t.error() == io::error::canceled);
    CHECK_EQ(f.drv.running(), 0u);
    CHECK(f.dev.tt.buffer.empty());
    CHECK_EQ(f.drv.split_counts().abandoned, 0u);
    // The pipe's toggle followed the packets that moved: the next transfer is in step.
    f.fn.to_host.clear();
    waiter next(f.out, f.filled(50));
    REQUIRE(f.finish(next));
    CHECK(next.status.has_value());
  }
}

TEST_CASE("dwc2 splits: a canceled transfer the TT never answers for ends after a bounded wait") {
  bulk_fixture f;
  f.dev.tt.never = true;
  waiter t(f.out, f.filled(64));
  f.drv.submit(t);
  f.turns(10);
  t.cancel();
  f.turns(dwc2::split_drain_microframes - 4);
  CHECK(!t.done);
  REQUIRE(f.settle(t, 12));
  CHECK(t.error() == io::error::canceled);
  CHECK_EQ(f.drv.split_counts().abandoned, 1u);
}

TEST_CASE("dwc2 splits: a read of a function with nothing to send is canceled while it waits") {
  bulk_fixture f;
  waiter t(f.in, f.pool.try_acquire());
  f.drv.submit(t);
  f.turns(50);
  t.cancel();
  REQUIRE(f.settle(t, 8));
  CHECK(t.error() == io::error::canceled);
}

TEST_CASE("dwc2 splits: a lost root port ends transfers that run and transfers that wait") {
  bulk_fixture f;
  f.dev.tt.slow = 20;
  waiter waits(f.in, f.pool.try_acquire());
  waiter runs(f.out, f.filled(100));
  f.drv.submit(waits);
  f.drv.submit(runs);
  f.turns(30);
  f.dev.detach();
  f.turns(3);
  REQUIRE(waits.done);
  REQUIRE(runs.done);
  CHECK(waits.error() == io::error::not_connected);
  CHECK(runs.error() == io::error::not_connected);
  CHECK_EQ(f.drv.stats().halt_timeouts, 0u);
}

TEST_CASE("dwc2 splits: shutdown fails a waiting transfer without waiting for its halt") {
  bulk_fixture f;
  waiter t(f.in, f.pool.try_acquire());
  f.drv.submit(t);
  f.turns(50);
  f.drv.shutdown();
  REQUIRE(t.done);
  CHECK(t.error() == io::error::closed);
  CHECK_EQ(f.drv.stats().halt_timeouts, 0u);
}

TEST_CASE("dwc2 splits: a device behind an unplugged hub fails its transfers") {
  bulk_fixture f;
  f.hub.unplug(ecm_port);
  waiter t(f.out, f.filled(10));
  REQUIRE(f.finish(t));
  REQUIRE(!t.status);
  CHECK(t.error() == io::error::io_failure);
}

} // namespace
