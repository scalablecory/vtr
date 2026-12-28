// dwc2::host<splits<Bus>, Dma> against the register model with a high-speed hub on the root
// port and full- and low-speed functions behind it, each reached through the hub's transaction
// translator (sim_tt.hpp): enumeration, the CDC-ECM and boot keyboard drivers, hubs behind
// hubs, a TT that is slow, busy or silent, lost transactions, interrupt packets fetched too
// late, stalls, cancellation and port loss at each point of a split. One turn of the loop is
// one microframe of virtual time. Every fixture checks on destruction that the model saw no
// broken rule and that every mapping was given back.
#include <vtr/coro/detached.hpp>
#include <vtr/dwc2/splits.hpp>
#include <vtr/dwc2/testing/sim_dwc2.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/cdc_ecm.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/hid_keyboard.hpp>
#include <vtr/usb/hub.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>

#include <array>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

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
  hub_model hub{8};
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
    const auto starts = f.dev.tt.starts;
    waiter good(f.out, f.filled(100));
    REQUIRE(f.finish(good));
    REQUIRE(good.status.has_value());
    CHECK_EQ(f.drv.split_counts().retries, 2u);
    if (complete) // two packets: the TT keeps an answer that was lost, and is asked for it again
      CHECK_EQ(f.dev.tt.starts - starts, 2u);
    REQUIRE(f.fn.from_host.size() == 1u);
    CHECK_EQ(f.fn.from_host[0].size(), 100u);

    lost = 3;
    waiter bad(f.out, f.filled(100));
    REQUIRE(f.finish(bad));
    REQUIRE(!bad.status);
    CHECK(bad.error() == io::error::io_failure);
    CHECK_EQ(f.drv.stats().transaction_errors, 1u);
    // A start split with no answer may have reached the TT too.
    CHECK_EQ(f.drv.split_counts().abandoned, 1u);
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

TEST_CASE("dwc2 splits: a report fetched too late ends its read, and so does the one after it") {
  keys_fixture f;
  for (std::uint8_t key = 4; key < 7; ++key)
    f.kbd.press(0, {key});
  waiter t(f.in, f.report());
  f.drv.submit(t);
  while (f.dev.tt.frames.empty())
    f.turn();
  f.deaf = 20;
  REQUIRE(f.settle(t, 24)); // the first report went with the late answer
  REQUIRE(!t.status);
  CHECK(t.error() == io::error::io_failure);
  CHECK_EQ(f.drv.split_counts().late, 1u);
  CHECK_EQ(f.drv.stats().frame_overruns, 1u);
  // The second comes with the data PID of a packet that this driver never saw, and is thrown away
  // by the core. The third is in step again.
  waiter second(f.in, f.report());
  REQUIRE(f.finish(second, 24));
  REQUIRE(!second.status);
  CHECK(second.error() == io::error::io_failure);
  CHECK_EQ(f.dev.repeats, 1u);
  CHECK_EQ(f.drv.stats().toggle_errors, 1u);
  waiter third(f.in, f.report());
  REQUIRE(f.finish(third, 24));
  REQUIRE(third.status.has_value());
  CHECK_EQ(std::to_integer<unsigned>(third.buffer.bytes()[2]), 6u);
}

// What goes wrong once, at one turn of a run of reads.
enum class fault : std::uint8_t { deaf_shortly, deaf_long, start_lost, ack_lost, complete_lost };

TEST_CASE("dwc2 splits: whenever something is lost, no report is missing between two good reads") {
  constexpr std::uint8_t first = 4, count = 12;
  for (const fault what : {fault::deaf_shortly, fault::deaf_long, fault::start_lost,
                           fault::ack_lost, fault::complete_lost}) {
    unsigned lost = 0;
    for (unsigned at = 0; at < count * 8u + 16; ++at) { // past the last report, a frame for each
      keys_fixture f;
      for (std::uint8_t n = 0; n < count; ++n)
        f.kbd.press(0, {static_cast<std::uint8_t>(first + n)});
      unsigned turn = 0, expected = first;
      bool told = false, over = false;
      for (int reads = 0; reads < 40 && !over; ++reads) {
        waiter t(f.in, f.report());
        f.drv.submit(t);
        for (unsigned waited = 0; !t.done; ++waited, ++turn) {
          REQUIRE(waited < 60u);
          if (turn == at) {
            if (what == fault::deaf_shortly || what == fault::deaf_long)
              f.deaf = what == fault::deaf_shortly ? 4 : 17;
            else
              (what == fault::start_lost ? f.dev.tt.lose_starts
               : what == fault::ack_lost ? f.dev.tt.lose_acks
                                         : f.dev.tt.lose_completes) = 1;
          }
          f.turn();
        }
        if (!t.status) {
          told = told || t.error() == io::error::io_failure;
          over = t.error() == io::error::timed_out && f.kbd.reports.empty();
          continue;
        }
        const unsigned got = std::to_integer<unsigned>(t.buffer.bytes()[2]);
        CHECK(got == expected || told);
        lost += got - expected;
        expected = got + 1;
        told = false;
      }
      CHECK(over);
      CHECK(expected == first + count || told);
    }
    CHECK((lost != 0) == (what != fault::start_lost)); // else this has shown nothing
  }
}

TEST_CASE("dwc2 splits: a start split that the core did not send has lost nothing") {
  keys_fixture f;
  f.kbd.press(0, {4});
  f.dev.tt.skip_starts = dwc2::split_tries - 1; // it is sent again
  waiter t(f.in, f.report());
  REQUIRE(f.finish(t, 40));
  REQUIRE(t.status.has_value());
  CHECK_EQ(std::to_integer<unsigned>(t.buffer.bytes()[2]), 4u);
  f.kbd.press(0, {5});
  f.dev.tt.skip_starts = dwc2::split_tries;
  waiter none(f.in, f.report());
  REQUIRE(f.finish(none, 40));
  REQUIRE(!none.status);
  CHECK(none.error() == io::error::timed_out);
  waiter later(f.in, f.report());
  REQUIRE(f.finish(later, 24));
  REQUIRE(later.status.has_value());
  CHECK_EQ(std::to_integer<unsigned>(later.buffer.bytes()[2]), 5u);
}

TEST_CASE("dwc2 splits: a driver that is always too late gives an interrupt write up") {
  bulk_fixture f;
  usb::pipe out = f.out;
  out.type = usb::transfer_type::interrupt;
  waiter t(out, f.filled(8));
  const auto starts = f.dev.tt.starts;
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
  CHECK_EQ(f.dev.tt.starts, starts + 3);
  // The packet had arrived, and a repeat of it is one that a device takes and drops (8.6.4).
  CHECK_EQ(f.dev.toggle_mismatches, 1u);
  f.dev.toggle_mismatches = 0;
}

TEST_CASE("dwc2 splits: an interrupt read the TT never answers fails with its frame") {
  keys_fixture f;
  f.dev.tt.never = true;
  waiter t(f.in, f.report());
  REQUIRE(f.finish(t, 16));
  REQUIRE(!t.status);
  CHECK(t.error() == io::error::io_failure);
  CHECK_EQ(f.drv.split_counts().late, 1u);
  f.turns(12);
  CHECK_EQ(f.drv.split_counts().abandoned, 0u); // the TT drops it with the frame
  CHECK(f.hub.tt_clears.empty());
}

TEST_CASE("dwc2 splits: a pipe a TT cannot carry is refused") {
  bulk_fixture f;
  usb::pipe big = f.in;
  big.max_packet = 128;
  waiter t(big, f.pool.try_acquire());
  REQUIRE(f.finish(t, 4));
  REQUIRE(!t.status);
  CHECK(t.error() == io::error::invalid_argument);
  usb::pipe slow = f.in;
  slow.speed = usb::speed::low; // whose packets have 8 bytes at most
  waiter low(slow, f.pool.try_acquire());
  REQUIRE(f.finish(low, 4));
  CHECK(low.error() == io::error::invalid_argument);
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

// --- several interrupt endpoints behind one TT --------------------------------------------------

// Seven keyboards on ports of `hub`; the first `on_second` of them are on a second high-speed
// hub behind it instead.
struct many_keys : fixture {
  static constexpr unsigned count = 7;
  static constexpr std::uint8_t second_port = 8, first_address = 10;

  explicit many_keys(usb::speed s, unsigned on_second = 0) : below(drv, ex, pool) {
    make_high_speed(second);
    if (on_second > 0) {
      hub.plug(second_port, &second);
      REQUIRE(enumerate(second_port, 2, second_d).has_value());
      io::result<void> r = std::unexpected(io::error::closed);
      REQUIRE(run(start_hub(below, second_d, r)));
      REQUIRE(r.has_value());
    }
    for (unsigned k = 0; k < count; ++k) {
      boards.push_back(std::make_unique<keyboard_model>(s));
      const auto port = static_cast<std::uint8_t>(k + 1);
      const auto address = static_cast<std::uint8_t>(first_address + k);
      const bool inner = k < on_second;
      (inner ? second : hub).unplug(port);
      (inner ? second : hub).plug(port, boards.back().get());
      usb::device d;
      io::result<void> r = std::unexpected(io::error::closed);
      REQUIRE(run(plug_in(*this, inner ? below : hd, port, address, d, r)));
      REQUIRE(r.has_value());
      boards.back()->configuration = 1;
      pipes[k] = usb::pipe{address, 1, usb::direction::in, usb::transfer_type::interrupt, 8, 10, s};
    }
  }
  static task<void> start_hub(hub_driver& h, usb::device& d, io::result<void>& out) {
    out = co_await h.start(d, {});
  }
  // Submits a read of each, or of the first `some`, in microframe `at` of a frame, with a
  // report there for it. With `packets` over 1, each read has room for as many, and there are
  // as many reports.
  void read_all(unsigned at, std::uint8_t key, unsigned packets = 1, unsigned some = count) {
    reads.clear();
    while ((dev.microframe & 7) != at)
      turn();
    for (unsigned k = 0; k < some; ++k) {
      for (unsigned i = 0; i < packets; ++i)
        boards[k]->press(0, {static_cast<std::uint8_t>(key + k)});
      const std::span<std::byte> room(bytes[k], std::size_t{8} * packets);
      reads.push_back(std::make_unique<waiter>(pipes[k], lease::borrow(room)));
      drv.submit(*reads.back());
    }
  }
  [[nodiscard]] unsigned done() const {
    unsigned n = 0;
    for (const auto& r : reads)
      n += r->done;
    return n;
  }
  // Every read has its own keyboard's report.
  void check_reports(std::uint8_t key) {
    for (unsigned k = 0; k < count; ++k) {
      REQUIRE(reads[k]->done);
      REQUIRE(reads[k]->status.has_value());
      CHECK_EQ(*reads[k]->status, 8u);
      CHECK_EQ(std::to_integer<unsigned>(reads[k]->buffer.bytes()[2]), key + k);
    }
  }

  hub_model second{8};
  hub_driver below;
  usb::device second_d;
  std::vector<std::unique_ptr<keyboard_model>> boards;
  std::array<usb::pipe, count> pipes{};
  alignas(64) std::byte bytes[count][64]{};
  std::vector<std::unique_ptr<waiter>> reads;
};

TEST_CASE("dwc2 splits: low-speed interrupt endpoints that share a TT do not collide") {
  many_keys f(usb::speed::low);
  for (unsigned at = 0; at < 8; ++at) {
    f.read_all(at, static_cast<std::uint8_t>(4 + at));
    f.turns(3 * 8);
    f.check_reports(static_cast<std::uint8_t>(4 + at));
  }
  CHECK_EQ(f.dev.tt.expired, 0u);
  CHECK_EQ(f.drv.split_counts().late, 0u);
  CHECK_EQ(f.drv.split_counts().retries, 0u);
}

TEST_CASE("dwc2 splits: six low-speed reports fit one frame, and the seventh is in the next") {
  many_keys f(usb::speed::low);
  f.read_all(6, 4); // the start splits go from microframe 0 on
  f.turns(1 + 8);
  CHECK_EQ(f.done(), 6u);
  f.turns(8);
  f.check_reports(4);
}

TEST_CASE("dwc2 splits: a frame's packets take no time from the next frame's") {
  many_keys f(usb::speed::low);
  const auto packets = f.drv.split_counts().packets;
  f.read_all(6, 4, 2); // 14 packets, six a frame
  f.turns(1 + 2 * 8);
  CHECK_EQ(f.drv.split_counts().packets - packets, 12u);
  f.turns(8);
  CHECK_EQ(f.done(), many_keys::count);
  CHECK_EQ(f.drv.split_counts().late, 0u);

  // Two endpoints fit a frame's first microframe together, in each frame.
  const auto deferred = f.drv.split_counts().deferred;
  f.read_all(6, 4, 4, 2);
  f.turns(1 + 4 * 8);
  CHECK_EQ(f.done(), 2u);
  CHECK_EQ(f.drv.split_counts().deferred, deferred);
}

TEST_CASE("dwc2 splits: full-speed interrupt endpoints that fit a TT together all go at once") {
  many_keys f(usb::speed::full);
  const auto before = f.drv.split_counts().deferred;
  f.read_all(6, 4); // the start splits go from microframe 0 on
  f.turns(1 + 8);
  f.check_reports(4);
  CHECK_EQ(f.drv.split_counts().deferred, before);
}

TEST_CASE("dwc2 splits: the TTs of two hubs have their interrupt packets side by side") {
  many_keys f(usb::speed::low, 3);
  f.read_all(6, 4); // the start splits go from microframe 0 on
  f.turns(1 + 8);
  f.check_reports(4); // three behind one hub, four behind the other
  CHECK_EQ(f.drv.split_counts().deferred, 1u);
  CHECK_EQ(f.drv.split_counts().late, 0u);
}

// --- a packet the hub has to drop ---------------------------------------------------------------

TEST_CASE("dwc2 splits: the hub drops the packet of a transfer canceled with no answer") {
  bulk_fixture f;
  f.dev.tt.never = true;
  waiter in(f.in, f.pool.try_acquire()); // the function has nothing to send
  f.drv.submit(in);
  f.turns(10);
  in.cancel();
  REQUIRE(f.settle(in, dwc2::split_drain_microframes + 12));
  CHECK(in.error() == io::error::canceled);
  REQUIRE(f.dev.tt.buffer.size() == 1u);
  f.dev.tt.never = false;
  f.turns(12);
  CHECK(f.dev.tt.buffer.empty());
  REQUIRE(f.hub.tt_clears.size() == 1u);
  CHECK_EQ(f.hub.tt_clears[0], 0x9052u); // bulk IN of endpoint 2 at address 5
  CHECK_EQ(f.drv.split_counts().cleared, 1u);
  CHECK_EQ(f.drv.split_counts().uncleared, 0u);
  CHECK_EQ(f.drv.running(), 0u);
  waiter out(f.out, f.filled(100)); // with one buffer, it had no other way through
  REQUIRE(f.finish(out, 100));
  CHECK(out.status.has_value());
  f.turns(2); // no start-of-frame interrupt is left on
  CHECK((f.dev.s.peek(dwc2::reg::gintmsk::offset) & dwc2::bits::gintsts_sof) == 0);
}

TEST_CASE("dwc2 splits: a packet that the TT took with its answers lost is dropped too") {
  bulk_fixture f;
  f.dev.tt.lose_acks = 3;
  waiter t(f.out, f.filled(30));
  REQUIRE(f.finish(t, 12));
  CHECK(t.error() == io::error::io_failure);
  f.turns(12);
  CHECK(f.dev.tt.buffer.empty());
  REQUIRE(f.hub.tt_clears.size() == 1u);
  CHECK_EQ(f.hub.tt_clears[0], 0x1052u);
  waiter in(f.in, f.pool.try_acquire());
  f.fn.to_host.push_back(usb::testing::bytes(30, std::byte{9}));
  REQUIRE(f.finish(in, 100));
  CHECK(in.status.has_value());
}

TEST_CASE(
    "dwc2 splits: a transfer canceled as its start split's answer is lost leaves the TT free") {
  bulk_fixture f;
  f.dev.tt.lose_acks = 1;
  waiter t(f.out, f.filled(30));
  f.drv.submit(t);
  f.turn(); // the start split is on the channel
  t.cancel();
  f.drv.poll(); // the driver knows before the TT answers
  REQUIRE(f.settle(t, 4));
  CHECK(t.error() == io::error::canceled);
  CHECK_EQ(f.dev.tt.lose_acks, 0u);
  f.turns(12);
  CHECK(f.dev.tt.buffer.empty());
  CHECK_EQ(f.drv.split_counts().cleared, 1u);
}

TEST_CASE("dwc2 splits: a control endpoint's packet is dropped in both directions") {
  for (const unsigned skip : {1u, 4u}) { // in the SETUP stage, and in the data stage
    bulk_fixture f;
    REQUIRE(f.enumerate(keyboard_port, 6, f.plugged).has_value());
    usb::pipe ep0 = f.plugged.ep0;
    waiter t(ep0, f.pool.try_acquire());
    t.setup = usb::get_descriptor(usb::descriptor::device, 0, 18);
    f.drv.submit(t);
    f.turns(skip);
    f.dev.tt.never = true;
    f.turns(4);
    t.cancel();
    REQUIRE(f.settle(t, dwc2::split_drain_microframes + 12));
    CHECK(t.error() == io::error::canceled);
    REQUIRE(f.dev.tt.buffer.size() == 1u);
    f.dev.tt.never = false;
    const auto starts = f.dev.tt.starts;
    waiter next(ep0, f.pool.try_acquire());
    next.setup = usb::get_descriptor(usb::descriptor::device, 0, 18);
    f.drv.submit(next);
    for (int i = 0; i < 20 && f.hub.tt_clears.size() < 2; ++i) {
      CHECK_EQ(f.dev.tt.starts, starts); // the endpoint waits for both requests
      f.turn();
    }
    CHECK(f.dev.tt.buffer.empty());
    REQUIRE(f.settle(next, 80));
    CHECK(next.status.has_value());
    REQUIRE(f.hub.tt_clears.size() == 2u);
    CHECK_EQ(f.hub.tt_clears[0], 0x0060u);
    CHECK_EQ(f.hub.tt_clears[1], 0x8060u);
    CHECK_EQ(f.drv.split_counts().cleared, 1u);
  }
}

TEST_CASE("dwc2 splits: a hub that refuses to drop a packet is not asked again") {
  bulk_fixture f;
  f.hub.stall_tt_clears = true;
  for (unsigned i = 1; i <= dwc2::max_channels + 2; ++i) { // and takes no place for good
    f.dev.tt.lose_starts = 3;
    waiter t(f.out, f.filled(30));
    REQUIRE(f.finish(t, 12));
    f.turns(20);
    CHECK_EQ(f.drv.split_counts().uncleared, i);
    CHECK_EQ(f.drv.running(), 0u);
  }
  CHECK_EQ(f.drv.split_counts().cleared, 0u);
  waiter next(f.out, f.filled(30));
  REQUIRE(f.finish(next, 20));
  CHECK(next.status.has_value());
}

TEST_CASE("dwc2 splits: what a dropped packet concerns waits for the hub, for a bounded time") {
  bulk_fixture f;
  f.dev.busy_control = 1;
  f.dev.tt.lose_starts = 3;
  waiter t(f.out, f.filled(30));
  REQUIRE(f.finish(t, 12));
  const auto starts = f.dev.tt.starts;
  waiter same(f.out, f.filled(30));
  waiter hub_status(f.hub_d.ep0, f.pool.try_acquire());
  hub_status.setup = usb::get_hub_status();
  f.drv.submit(same);
  f.drv.submit(hub_status);
  f.turns(dwc2::split_clear_microframes - 20);
  CHECK_EQ(f.dev.tt.starts, starts);
  CHECK_EQ(f.drv.running(), 1u); // the driver's own request
  waiter other(f.in, f.pool.try_acquire());
  f.fn.to_host.push_back(usb::testing::bytes(30, std::byte{9}));
  REQUIRE(f.finish(other, 12)); // another endpoint does not wait
  CHECK(other.status.has_value());
  REQUIRE(f.settle(same, 40));
  CHECK(same.status.has_value());
  CHECK_EQ(f.drv.split_counts().uncleared, 1u);
  f.dev.busy_control = 0;
  REQUIRE(f.settle(hub_status, 20));
  CHECK(hub_status.status.has_value());
}

TEST_CASE("dwc2 splits: a packet is dropped after the request the hub is busy with") {
  bulk_fixture f;
  f.dev.busy_control = 1;
  waiter hub_status(f.hub_d.ep0, f.pool.try_acquire());
  hub_status.setup = usb::get_hub_status();
  f.drv.submit(hub_status);
  f.turns(2);
  f.dev.tt.lose_starts = 3;
  waiter t(f.out, f.filled(30));
  REQUIRE(f.finish(t, 12));
  f.turns(20);
  CHECK_EQ(f.drv.running(), 1u);
  f.dev.busy_control = 0;
  REQUIRE(f.settle(hub_status, 20));
  f.turns(20);
  CHECK_EQ(f.drv.split_counts().cleared, 1u);
}

TEST_CASE("dwc2 splits: more packets to drop than the driver remembers are counted") {
  bulk_fixture f;
  f.dev.busy_control = 1;
  f.dev.tt.lose_starts = 1000;
  std::vector<unsigned> given_up;
  for (unsigned i = 0; i <= dwc2::max_channels; ++i) {
    const auto ep = static_cast<std::uint8_t>(1 + i % 15);
    const bool in = i >= 15;
    usb::pipe pipe{5,
                   ep,
                   in ? usb::direction::in : usb::direction::out,
                   usb::transfer_type::bulk,
                   64,
                   0,
                   usb::speed::full};
    waiter t(pipe, in ? f.pool.try_acquire() : f.filled(30));
    REQUIRE(f.finish(t, 12));
    given_up.push_back((in ? 0x9050u : 0x1050u) + ep);
  }
  CHECK_EQ(f.drv.split_counts().abandoned, dwc2::max_channels + 1u);
  CHECK_EQ(f.drv.split_counts().uncleared, 1u);
  f.dev.busy_control = 0;
  f.dev.tt.lose_starts = 0;
  f.turns(10 * dwc2::max_channels);
  CHECK_EQ(f.drv.split_counts().cleared, dwc2::max_channels + 0u);
  REQUIRE(f.hub.tt_clears.size() == dwc2::max_channels);
  for (unsigned i = 0; i < dwc2::max_channels; ++i) // in the order they were given up
    CHECK_EQ(f.hub.tt_clears[i], given_up[i]);
}

TEST_CASE("dwc2 splits: a reset, a lost port and a shutdown end the wait for a hub") {
  for (const int how : {0, 1, 2}) {
    bulk_fixture f;
    f.dev.busy_control = 1;
    f.dev.tt.lose_starts = 6;
    waiter first(f.out, f.filled(30)), second(f.in, f.pool.try_acquire());
    REQUIRE(f.finish(first, 12));
    REQUIRE(f.finish(second, 12));
    CHECK_EQ(f.drv.running(), 1u);
    if (how == 0)
      f.drv.set_port_reset(true);
    else if (how == 1)
      f.dev.detach();
    else
      f.drv.shutdown();
    f.turns(6);
    CHECK_EQ(f.drv.running(), 0u);
    CHECK(f.hub.tt_clears.empty());
    CHECK_EQ(f.drv.split_counts().cleared, 0u);
    if (how == 0) // the second packet is forgotten: the reset emptied the hub
      CHECK_EQ(f.drv.split_counts().uncleared, 1u);
    CHECK_EQ(f.drv.stats().halt_timeouts, 0u);
  }
}

} // namespace
