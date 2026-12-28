// What the tests of split transactions stand on: dwc2::host<splits<Bus>, Dma> on the register
// model, with a high-speed hub on the root port and full- and low-speed functions behind it, each
// reached through the hub's transaction translator (sim_tt.hpp). One turn of the loop is one
// microframe of virtual time. Every fixture checks on destruction that the model saw no broken
// rule and that every mapping was given back.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dwc2/splits.hpp>
#include <vtr/dwc2/testing/sim_dwc2.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/hub.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>

namespace split_bed {

using namespace vtr;
using dwc2::testing::host_dma;
using dwc2::testing::sim_dwc2;
using usb::testing::ecm_model;
using usb::testing::hub_model;
using usb::testing::keyboard_model;

using driver = dwc2::host<dwc2::splits<sim_dwc2::space::bus_type>, host_dma>;
using hub_driver = usb::hub_device<driver, exec::executor, buffer_pool>;

inline constexpr auto microframe = time::microseconds(125);
inline constexpr std::uint8_t ecm_port = 2, keyboard_port = 3;

inline void make_high_speed(hub_model& hub) {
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

// The hub with an ECM function and a keyboard in it, started; neither of them is enumerated.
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

} // namespace split_bed
