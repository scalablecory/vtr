// usb::hid::keyboard over the simulated host with a boot keyboard model written from HID
// 1.11 (appendix B and F, 7.2.4 and 7.2.6): one configuration, interface 0 of class HID,
// subclass boot, protocol keyboard, a HID descriptor, interrupt IN endpoint 1 (8 bytes,
// bInterval 10); SET_PROTOCOL and SET_IDLE taken (or stalled); reports from a queue, a NAK
// when it is empty.
#include <cstring>
#include <deque>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/testing/heap_filler.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/hid_keyboard.hpp>
#include <vtr/usb/testing/sim_host.hpp>

using namespace vtr;
using namespace vtr::usb;
using usb::testing::bytes;
using usb::testing::put;
using usb::testing::reply;
using usb::testing::sim_host;

namespace {

class keyboard_model : public usb::testing::standard_function {
public:
  keyboard_model() {
    put(device_descriptor, {18, descriptor::device, 0x00, 0x02, 0, 0, 0, max_packet0, 0x27, 0x06,
                            0x01, 0x00, 0, 1, 0, 0, 0, 1});
    bytes c;
    put(c, {9, descriptor::configuration, 0, 0, 1, 1, 0, 0xa0, 50});
    put(c, {9, descriptor::interface, 0, 0, 1, hid::class_hid, hid::subclass_boot,
            hid::protocol_keyboard, 0});
    put(c, {9, 0x21, 0x11, 0x01, 0, 1, 0x22, 63, 0}); // HID 1.11, one report descriptor
    put(c, {7, descriptor::endpoint, 0x81, 3, 8, 0, 10});
    c[2] = static_cast<std::byte>(c.size());
    configurations = {c};
  }
  std::deque<bytes> reports;
  int protocol = -1, idle = -1;
  bool refuse_idle = false, refuse_protocol = false, stall_reports = false;
  bool halted = false; // STALL until CLEAR_FEATURE(ENDPOINT_HALT) of 0x81 (9.4.5)
  unsigned halts_cleared = 0;

  void press(std::uint8_t modifiers, std::initializer_list<std::uint8_t> keys) {
    bytes r(8, std::byte{0});
    r[0] = std::byte{modifiers};
    std::size_t i = 2;
    for (auto k : keys)
      r[i++] = std::byte{k};
    reports.push_back(r);
  }
  reply in(std::uint8_t ep, std::size_t max, bytes& data) override {
    data.clear();
    if (configuration != 1 || ep != 1 || stall_reports || halted)
      return reply::stall;
    if (reports.empty())
      return reply::nak;
    data = reports.front();
    if (data.size() > max)
      data.resize(max);
    reports.pop_front();
    return reply::ack;
  }
  reply out(std::uint8_t, std::span<const std::byte>) override { return reply::stall; }

protected:
  void on_clear_halt(std::uint8_t ep) override {
    if (ep == 0x81) {
      halted = false;
      ++halts_cleared;
    }
  }
  reply class_request(const setup_packet& s, std::span<const std::byte>, bytes&) override {
    if (s.request_type != (request_type::class_ | request_type::to_interface) || s.index != 0)
      return reply::stall;
    if (s.request == hid::request_set_protocol && !refuse_protocol) {
      protocol = s.value;
      return reply::ack;
    }
    if (s.request == hid::request_set_idle && !refuse_idle) {
      idle = s.value >> 8;
      return reply::ack;
    }
    return reply::stall;
  }
};

using kbd_t = hid::keyboard<sim_host, exec::executor, 8>;

struct fixture {
  fixture(bool start = true) : kbd(hc, ex) {
    hc.attach(&fn);
    if (start)
      bring_up();
  }
  ~fixture() {
    stop.request_cancel();
    settle();
    hc.shutdown();
  }
  sim::world w;
  sim::virtual_clock clock{w};
  exec::fixed_executor<32> ex{time::clock_ref(clock)};
  sim_host hc;
  keyboard_model fn;
  fixed_buffer_pool<256, 4> pool;
  device d;
  kbd_t kbd;
  io::cancel_source stop;
  io::result<void> started = std::unexpected(io::error::closed);
  exec::testing::heap_filler* filler = nullptr; // keeps the timer heap full while set

  bool run(task<void> t, time::duration limit = time::seconds(30)) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    const time::instant end = w.now() + limit;
    for (int spins = 0; !hook.done; ++spins) {
      if (spins > 1'000'000)
        return false;
      bool progress = ex.fire_timers() > 0;
      if (filler != nullptr)
        filler->pass();
      progress |= ex.run_ready(32) > 0;
      progress |= hc.poll();
      if (progress)
        continue;
      const time::instant dl = ex.next_timer();
      if (dl == time::instant::max() || dl > end)
        return false;
      w.wait(dl);
    }
    return true;
  }
  static task<void> up(fixture& f) {
    auto spd = co_await reset_root_port(f.hc, f.ex, {});
    lease buf = f.pool.try_acquire();
    if (!spd || !co_await enumerate(f.hc, f.ex, *spd, 1, buf, f.d, {}) ||
        !co_await read_configuration(f.hc, f.ex, f.d, 0, buf, {}))
      co_return;
    const auto k = hid::find_keyboard(buf.bytes());
    if (!k) {
      f.started = std::unexpected(io::error::unsupported);
      co_return;
    }
    f.started = co_await f.kbd.start(f.d, *k, std::move(buf), {});
  }
  void bring_up() { REQUIRE(run(up(*this))); }
  static task<void> idle_for(exec::executor& ex, time::duration t) { co_await ex.sleep_for(t); }
  void settle(time::duration t = time::milliseconds(50)) { (void)run(idle_for(ex, t)); }
  static task<void> run_kbd(kbd_t& k, io::cancel_token t) { co_await k.run(t); }
  void start_run() { start_detached(run_kbd(kbd, stop.token()), nullptr); }
  std::string typed() {
    std::string s;
    while (auto e = kbd.next())
      if (e->pressed && e->ascii)
        s += e->ascii;
    return s;
  }
};

} // namespace

TEST_CASE("hid: a boot keyboard interface is found with its interrupt endpoint") {
  keyboard_model m;
  const auto k = hid::find_keyboard(m.configurations[0]);
  REQUIRE(k.has_value());
  CHECK_EQ(k->interface, 0);
  CHECK_EQ(k->in.address, 0x81);
  CHECK_EQ(k->in.interval, 10);
  auto mouse = m.configurations[0];
  mouse[16] = std::byte{2}; // protocol: mouse
  CHECK(!hid::find_keyboard(mouse));
}

TEST_CASE("hid: reports parse; short ones and the phantom state do not") {
  bytes r(8, std::byte{0});
  r[0] = std::byte{0x02};
  r[2] = std::byte{0x04};
  const auto p = hid::parse_report(r);
  REQUIRE(p.has_value());
  CHECK_EQ(p->modifiers, 0x02);
  CHECK(p->holds(0x04));
  CHECK(!hid::parse_report(std::span<const std::byte>(r).first(7)));
  bytes phantom(8, std::byte{hid::usage_error_rollover});
  CHECK(!hid::parse_report(phantom));
}

TEST_CASE("hid: usages map to US characters with and without shift") {
  CHECK_EQ(hid::to_ascii(0x04, 0), 'a');
  CHECK_EQ(hid::to_ascii(0x1d, 0x20), 'Z'); // right shift
  CHECK_EQ(hid::to_ascii(0x1e, 0x02), '!');
  CHECK_EQ(hid::to_ascii(0x27, 0), '0');
  CHECK_EQ(hid::to_ascii(0x28, 0), '\n');
  CHECK_EQ(hid::to_ascii(0x2c, 0), ' ');
  CHECK_EQ(hid::to_ascii(0x38, 0x02), '?');
  CHECK_EQ(hid::to_ascii(0x3a, 0), 0); // F1 types nothing
}

TEST_CASE("hid: start selects the boot protocol and an idle rate of 0") {
  fixture f;
  REQUIRE(f.started.has_value());
  CHECK(f.kbd.ready());
  CHECK_EQ(f.fn.configuration, 1);
  CHECK_EQ(f.fn.protocol, 0);
  CHECK_EQ(f.fn.idle, 0);
  CHECK(f.kbd.poll_period == time::milliseconds(10));
}

TEST_CASE("hid: a keyboard that stalls SET_IDLE is used; one that stalls SET_PROTOCOL is not") {
  {
    fixture f(false);
    f.fn.refuse_idle = true;
    f.bring_up();
    REQUIRE(f.started.has_value());
    CHECK_EQ(f.kbd.stats().idle_refused, 1u);
  }
  fixture f(false);
  f.fn.refuse_protocol = true;
  f.bring_up();
  REQUIRE(!f.started.has_value());
  CHECK(f.started.error() == io::error::unsupported);
  CHECK(!f.kbd.ready());
}

TEST_CASE("hid: key presses and releases become events and characters") {
  fixture f;
  REQUIRE(f.started.has_value());
  f.start_run();
  f.fn.press(0x02, {0x0b});       // shift + h
  f.fn.press(0x00, {});           // all up
  f.fn.press(0x00, {0x0c});       // i
  f.fn.press(0x00, {0x0c, 0x1e}); // i held, 1 pressed
  f.fn.press(0x00, {});
  f.settle(time::milliseconds(200));
  // shift down, H down, shift up, H up, i down, 1 down, i up, 1 up
  std::vector<hid::key_event> ev;
  while (auto e = f.kbd.next())
    ev.push_back(*e);
  REQUIRE(ev.size() == 8u);
  CHECK(ev[0].usage == hid::usage_left_control + 1 && ev[0].pressed);
  CHECK(ev[1].usage == 0x0b && ev[1].pressed && ev[1].ascii == 'H');
  CHECK(ev[2].usage == hid::usage_left_control + 1 && !ev[2].pressed);
  CHECK(ev[3].usage == 0x0b && !ev[3].pressed);
  CHECK(ev[4].ascii == 'i');
  CHECK(ev[5].ascii == '1'); // a second key while the first is held
  CHECK(ev[6].usage == 0x0c && !ev[6].pressed);
  CHECK(ev[7].usage == 0x1e && !ev[7].pressed);
  CHECK_EQ(f.kbd.stats().reports, 5u);
}

TEST_CASE("hid: short reports and the phantom state are dropped and keep the state") {
  fixture f;
  REQUIRE(f.started.has_value());
  f.start_run();
  f.fn.press(0, {0x04});
  f.fn.reports.push_back(bytes(4, std::byte{0}));
  f.fn.reports.push_back(bytes(8, std::byte{hid::usage_error_rollover}));
  f.fn.press(0, {});
  f.settle(time::milliseconds(200));
  CHECK_EQ(f.kbd.stats().bad_reports, 1u);
  CHECK_EQ(f.kbd.stats().phantom, 1u);
  // a pressed, then released: no phantom release or re-press in between
  auto a = f.kbd.next();
  auto b = f.kbd.next();
  REQUIRE(a && b);
  CHECK(a->pressed);
  CHECK(!b->pressed);
  CHECK(!f.kbd.next());
}

TEST_CASE("hid: a full event ring drops the newest events and counts them") {
  fixture f;
  REQUIRE(f.started.has_value());
  f.start_run();
  for (int i = 0; i < 6; ++i) {
    f.fn.press(0, {static_cast<std::uint8_t>(0x04 + i)});
    f.fn.press(0, {});
  }
  f.settle(time::milliseconds(300));
  CHECK_EQ(f.kbd.pending(), 8u);
  CHECK_EQ(f.kbd.stats().events_dropped, 4u);
  CHECK_EQ(f.typed(), "abcd"); // the oldest kept
}

TEST_CASE("hid: a stalling endpoint is read once per period, not in a spin") {
  fixture f;
  REQUIRE(f.started.has_value());
  f.fn.stall_reports = true;
  f.start_run();
  f.settle(time::seconds(1));
  CHECK(f.kbd.stats().read_errors >= 90u);
  CHECK(f.kbd.stats().read_errors <= 101u);
}

namespace {
// Takes every free slot of the timer heap with a deadline `hold` from now (none is armed
// with them taken), then waits until a slot frees.
// Runs while the filler keeps the heap full (it takes every slot a timer frees before a
// task runs, so each of the reader's waits is refused).
task<void> hold_heap(exec::executor& ex, exec::testing::heap_filler& fill) {
  while (fill.filling())
    (void)co_await ex.wait_timer_room();
}
} // namespace

TEST_CASE("hid: with the timer heap full the reader waits for a timer, not in a spin") {
  // The read loop's wait went through io::pause_until, which yields once when no timer
  // can be armed: the loop read the endpoint back to back while the heap stayed full
  // (finding P13B-C1).
  fixture f;
  REQUIRE(f.started.has_value());
  f.fn.stall_reports = true; // every read fails at once: only the wait paces the loop
  f.start_run();
  f.settle(time::milliseconds(100));
  const auto errors0 = f.kbd.stats().read_errors;
  exec::testing::heap_filler fill(f.ex, f.ex.now() + time::seconds(2));
  fill.pass();
  f.filler = &fill;
  REQUIRE(f.run(hold_heap(f.ex, fill))); // a spin never reaches the end: the run fails
  f.filler = nullptr;
  // Two seconds full: at most the read in progress when it filled.
  CHECK(f.kbd.stats().read_errors <= errors0 + 1);
  CHECK(f.kbd.stats().timer_failures >= 1u);
  const auto errors1 = f.kbd.stats().read_errors;
  f.settle(time::seconds(1)); // timers again: a read every period
  CHECK(f.kbd.stats().read_errors >= errors1 + 90);
  CHECK(f.kbd.stats().read_errors <= errors1 + 101);
}

TEST_CASE("hid: typing a line") {
  fixture f;
  REQUIRE(f.started.has_value());
  f.start_run();
  std::string line;
  // h e l l o Enter, read as they come (the ring holds 8 events)
  for (std::uint8_t k : std::initializer_list<std::uint8_t>{0x0b, 0x08, 0x0f, 0x0f, 0x12, 0x28}) {
    f.fn.press(0, {k});
    f.fn.press(0, {});
    f.settle(time::milliseconds(30));
    line += f.typed();
  }
  CHECK_EQ(line, "hello\n");
  CHECK_EQ(f.kbd.stats().events_dropped, 0u);
}

// --- review 2026-12-12-p13b-sd-lan95xx: P13BS-6, 10, 11, 19 --------------------------------

TEST_CASE("hid: a usage repeated in one report is one press and one release") {
  fixture f;
  REQUIRE(f.started.has_value());
  f.start_run();
  f.fn.press(0, {0x04, 0x04, 0x04}); // a hostile or broken keyboard
  f.fn.press(0, {0x05, 0x04, 0x05}); // a still held; b pressed, twice over
  f.fn.press(0, {});
  f.settle(time::milliseconds(100));
  CHECK_EQ(f.kbd.stats().events, 4u); // a down, b down, a up, b up
  CHECK_EQ(f.typed(), "ab");
}

TEST_CASE("hid: POSTFail and ErrorUndefined reports, alone or among keys, keep the state") {
  fixture f;
  REQUIRE(f.started.has_value());
  f.start_run();
  f.fn.press(0, {0x04});                             // a down
  f.fn.press(0, {hid::usage_post_fail, 0x05});       // an error report: no b, no a up
  f.fn.press(0, {0x04, hid::usage_error_undefined}); // likewise
  f.fn.reports.push_back(bytes(8, std::byte{hid::usage_post_fail})); // self-test failed
  f.fn.press(0, {});                                                 // a up
  f.settle(time::milliseconds(200));
  CHECK_EQ(f.kbd.stats().phantom, 3u);
  CHECK_EQ(f.kbd.stats().events, 2u);
  auto a = f.kbd.next();
  auto b = f.kbd.next();
  REQUIRE(a && b);
  CHECK(a->usage == 0x04 && a->pressed);
  CHECK(b->usage == 0x04 && !b->pressed);
  bytes mixed(8, std::byte{0});
  mixed[2] = std::byte{0x04};
  mixed[3] = std::byte{hid::usage_error_rollover};
  CHECK(!hid::parse_report(mixed));
}

TEST_CASE("hid: a halted endpoint is cleared and the keyboard reads on") {
  fixture f;
  REQUIRE(f.started.has_value());
  f.fn.halted = true;
  f.fn.press(0, {0x0b});
  f.fn.press(0, {});
  f.start_run();
  f.settle(time::milliseconds(100));
  CHECK_EQ(f.fn.halts_cleared, 1u);
  CHECK_EQ(f.kbd.stats().halts, 1u);
  CHECK_EQ(f.typed(), "h");
}

TEST_CASE("hid: an endpoint of more than 64 bytes is not taken") {
  keyboard_model m;
  auto big = m.configurations[0];
  // The endpoint descriptor is the last 7 bytes: wMaxPacketSize 512.
  const std::size_t ep = big.size() - 7;
  big[ep + 4] = std::byte{0x00};
  big[ep + 5] = std::byte{0x02};
  CHECK(!hid::find_keyboard(big));
  // And start() refuses one built by hand.
  fixture f(false);
  struct up_big {
    static task<void> run(fixture& f, io::result<void>& out) {
      auto spd = co_await reset_root_port(f.hc, f.ex, {});
      lease buf = f.pool.try_acquire();
      if (!spd || !co_await enumerate(f.hc, f.ex, *spd, 1, buf, f.d, {}))
        co_return;
      hid::keyboard_function k;
      k.configuration = 1;
      k.in.address = 0x81;
      k.in.type = transfer_type::interrupt;
      k.in.max_packet = 512;
      k.in.interval = 1;
      out = co_await f.kbd.start(f.d, k, std::move(buf), {});
    }
  };
  io::result<void> out = std::unexpected(io::error::closed);
  REQUIRE(f.run(up_big::run(f, out)));
  REQUIRE(!out.has_value());
  CHECK(out.error() == io::error::invalid_argument);
  CHECK(!f.kbd.ready());
}
