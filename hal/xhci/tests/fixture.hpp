// The xHCI driver tests' fixture: the register model (sim_xhci.hpp) with usb::testing
// functions on its ports, the driver over it, an executor on virtual time and the run
// loop. On destruction it checks that the model saw no access a controller would refuse,
// no broken rule and no toggle out of step, and that every mapping and page was given back.
#pragma once

#include <cstdio>
#include <cstring>
#include <vtr/allocators/allocator.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/testing/packet_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/memory.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/cdc_ecm.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/hub.hpp>
#include <vtr/usb/recovery.hpp>
#include <vtr/xhci/testing/sim_xhci.hpp>
#include <vtr/xhci/xhci.hpp>

namespace xt {

using namespace vtr;
using usb::testing::ecm_model;
using usb::testing::hub_model;
using xhci::testing::host_dma;
using xhci::testing::sim_xhci;

using model_bus = sim_xhci::bus_type;
using page_source = sim::faulty_allocator<>;
using driver = xhci::host<model_bus, host_dma, alloc::allocator_ref<page_source>>;
using root = xhci::port_view<driver>;
using ecm = usb::cdc::ecm_device<driver, exec::executor, 8>;

// A clock that moves 100 us each time it is read, so the driver's bounded waits end
// after a bounded number of register reads whatever the executor does.
struct ticking_clock {
  time::instant t{};
  time::instant now() noexcept {
    t = t + time::microseconds(100);
    return t;
  }
};

// The USB 3 port the tests use first, and a USB 2 one (the model's numbering: 1 to 4 are
// USB 3, 5 to 8 USB 2).
inline constexpr unsigned usb3_port = 1, usb2_port = 5;

// The ECM model's options for a speed: bulk packets of 64 (full), 512 (high), 1024 (super).
inline ecm_model::options ecm_at(usb::speed s) {
  ecm_model::options o;
  o.bulk_packet = s == usb::speed::super ? 1024 : s == usb::speed::high ? 512 : 64;
  return o;
}
// Makes `f` a device of speed `s` (its descriptor's bcdUSB and bMaxPacketSize0 too).
inline void make_speed(usb::testing::standard_function& f, usb::speed s) {
  f.speed = s;
  f.max_packet0 = s == usb::speed::super ? 512 : s == usb::speed::low ? 8 : 64;
  if (s == usb::speed::super) { // bcdUSB 3.0, 09h: 2^9
    f.device_descriptor[2] = std::byte{0x00};
    f.device_descriptor[3] = std::byte{0x03};
    f.device_descriptor[7] = std::byte{9};
  } else {
    f.device_descriptor[7] = std::byte{static_cast<std::uint8_t>(f.max_packet0)};
  }
}

template <class Driver = driver>
struct basic_fixture {
  explicit basic_fixture(sim_xhci::options mo = {}, bool start = true) : dev(dma, mo) {
    if (start)
      init();
  }
  ~basic_fixture() {
    drv.shutdown();
    for (const auto& v : dev.violations)
      std::fprintf(stderr, "  driver broke a controller rule: %s\n", v.c_str());
    CHECK(dev.violations.empty());
    CHECK_EQ(dev.faults, 0u);
    CHECK_EQ(dev.toggle_mismatches, 0u);
    CHECK_EQ(dma.mismatched, 0);
    CHECK_EQ(dma.live(), 0);
    CHECK_EQ(pages.pages_held(), 0u);
  }
  basic_fixture(const basic_fixture&) = delete;
  basic_fixture& operator=(const basic_fixture&) = delete;

  void init() {
    auto r = drv.init(dev.bus(), sim_xhci::window, dma, time::clock_ref(tick));
    ok = r.has_value();
    if (!ok) {
      err = r.error();
      std::fprintf(stderr, "  init failed: %d\n", static_cast<int>(err));
    }
  }

  host_dma dma;
  sim_xhci dev;
  ticking_clock tick;
  page_source pages{1}; // the driver's memory
  Driver drv{alloc::allocator_ref(pages)};
  bool ok = false;
  xhci::init_error err{};
  sim::world w;
  sim::virtual_clock clock{w};
  exec::executor ex{time::clock_ref(clock)};
  // 4 KiB slots: an ECM receive at 1024-byte packets needs 3 KiB (receive_room).
  fixed_buffer_pool<4096, 32> pool;
  bool step_model = true;

  // Runs until `t` finishes; false on a stall, after `limit` of virtual time or after
  // `max_spins` turns of the loop.
  bool run(task<void> t, time::duration limit = time::seconds(60), int max_spins = 400'000) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    const time::instant end = w.now() + limit;
    for (int spins = 0; !hook.done; ++spins) {
      if (spins > max_spins)
        return false;
      ex.fire_timers();
      ex.run_ready(64);
      bool progress = false;
      if (step_model)
        progress |= dev.step();
      progress |= drv.poll();
      if (progress || ex.has_ready())
        continue;
      if (hook.done)
        return true;
      const time::instant d = ex.next_timer();
      if (d == time::instant::max() || d > end)
        return false;
      w.wait(d);
    }
    return true;
  }
  static task<void> sleep_task(exec::executor& ex, time::duration span) {
    co_await ex.sleep_for(span);
  }
  void settle(time::duration span = time::milliseconds(30)) { REQUIRE(run(sleep_task(ex, span))); }
  // Polls without the executor (the model and the driver only).
  void spin(int n = 50) {
    for (int i = 0; i < n; ++i) {
      if (step_model)
        dev.step();
      drv.poll();
    }
  }
};
using fixture = basic_fixture<>;

template <class F>
task<void> bring_up(F& f, unsigned port, std::uint8_t address, usb::device& d,
                    io::result<void>& out) {
  auto rp = f.drv.root_port(port);
  auto s = co_await usb::reset_root_port(rp, f.ex, {});
  if (!s) {
    out = std::unexpected(s.error());
    co_return;
  }
  lease scratch = f.pool.try_acquire();
  out = co_await usb::enumerate(f.drv, f.ex, *s, address, scratch, d, {});
}

template <class F>
io::result<void> enumerate_on(F& f, unsigned port, std::uint8_t address, usb::device& d) {
  io::result<void> r = std::unexpected(io::error::closed);
  if (!f.run(bring_up(f, port, address, d, r)))
    return std::unexpected(io::error::timed_out);
  return r;
}

template <class H>
task<void> control_task(H& h, exec::executor& ex, usb::pipe& p, usb::setup_packet s, lease l,
                        io::completion<std::size_t>& out, io::cancel_token t = {}) {
  out = co_await usb::control(h, ex, p, s, std::move(l), t);
}
template <class H>
task<void> transfer_task(H& h, usb::pipe& p, lease l, io::cancel_token t,
                         io::completion<std::size_t>& out) {
  out = co_await usb::submit(h, p, std::move(l), t);
}

template <class F>
io::completion<std::size_t> request(F& f, usb::pipe& p, usb::setup_packet s, lease l) {
  io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
  REQUIRE(f.run(control_task(f.drv, f.ex, p, s, std::move(l), out)));
  return out;
}

// Brings up the ECM function of device `d` (enumerated) on `e`.
template <class F, class E>
task<void> start_ecm(F& f, usb::device& d, E& e, io::result<void>& out) {
  lease buf = f.pool.try_acquire();
  auto fn = co_await usb::cdc::find_function(f.drv, f.ex, d, buf, {});
  if (!fn) {
    out = std::unexpected(fn.error());
    co_return;
  }
  out = co_await e.start(d, *fn, std::move(buf), {});
}

// ECM's data endpoints straight (as xhci_test.cpp's bulk_fixture).
struct pipes : fixture {
  explicit pipes(usb::speed s = usb::speed::high, sim_xhci::options mo = {})
      : fixture(mo), fn(ecm_at(s)) {
    make_speed(fn, s);
    port = s == usb::speed::super ? usb3_port : usb2_port;
    dev.attach(port, &fn);
    REQUIRE(ok);
    connect();
  }
  // Enumerates the function and puts its data endpoints in use.
  void connect() {
    REQUIRE(enumerate_on(*this, port, 1, d).has_value());
    REQUIRE(request(*this, d.ep0, usb::set_configuration(2), pool.try_acquire()).status);
    REQUIRE(request(*this, d.ep0, usb::set_interface(1, 1), pool.try_acquire()).status);
    in = usb::pipe{
        1,     2,    usb::direction::in, usb::transfer_type::bulk, fn.o_.bulk_packet, 0, d.speed,
        false, false};
    out = in;
    out.dir = usb::direction::out;
    slot = drv.slot_of(1);
  }
  io::completion<std::size_t> transfer(usb::pipe& p, lease l, io::cancel_token t = {}) {
    io::completion<std::size_t> o{std::unexpected(io::error::closed), {}};
    REQUIRE(run(transfer_task(drv, p, std::move(l), t, o)));
    return o;
  }
  lease data(std::size_t n, std::uint8_t k = 1) {
    lease l = pool.try_acquire();
    auto s = l.append(static_cast<std::uint32_t>(n));
    for (std::size_t i = 0; i < n; ++i)
      s[i] = static_cast<std::byte>(k + i);
    return l;
  }
  // A round trip each way still works, toggles in step (the fixture checks).
  void still_works(std::uint8_t k = 9) {
    REQUIRE(transfer(out, data(100, k)).status.has_value());
    fn.to_host.push_back(usb::testing::bytes(100, std::byte{k}));
    auto r = transfer(in, pool.try_acquire());
    REQUIRE(r.status.has_value());
    CHECK_EQ(*r.status, 100u);
  }
  ecm_model fn;
  unsigned port = 0;
  std::uint8_t slot = 0;
  usb::device d;
  usb::pipe in{}, out{};
};

// A bulk IN with no data to read yet: on its ring, its buffer mapped.
struct waiting_read : detached_hook {
  waiting_read(pipes& f, io::cancel_token t = {}) {
    on_done = [](detached_hook* h) noexcept { static_cast<waiting_read*>(h)->done = true; };
    lease buffer = f.pool.try_acquire();
    storage = buffer.storage();
    start_detached(transfer_task(f.drv, f.in, std::move(buffer), t, out), this);
    f.spin(10);
    REQUIRE(!done);
    REQUIRE(f.dma.buffers() == 1);
  }
  bool failed_with(io::error e) const { return done && !out.status && out.status.error() == e; }
  bool closed() const { return failed_with(io::error::closed); }
  io::completion<std::size_t> out{std::unexpected(io::error::timed_out), {}};
  const std::byte* storage = nullptr;
  bool done = false;
};

// The ECM model on a port, enumerated and started, for the packet contract.
struct ecm_fixture : fixture {
  explicit ecm_fixture(usb::speed spd = usb::speed::super, sim_xhci::options mo = {})
      : fixture(mo), fn(ecm_at(spd)), e(drv, ex),
        port(spd == usb::speed::super ? usb3_port : usb2_port) {
    make_speed(fn, spd);
    dev.attach(port, &fn);
    REQUIRE(ok);
    if (enumerate_on(*this, port, 1, d)) {
      io::result<void> r = std::unexpected(io::error::closed);
      up = run(start_ecm(*this, d, e, r)) && r.has_value();
    }
  }
  ecm_model fn;
  usb::device d;
  ecm e;
  unsigned port; // the root port the function is plugged into
  bool up = false;

  using device_type = ecm;
  // ECM's frame limit is wMaxSegmentSize, tag or not.
  static constexpr bool refuses_vlan_tag = true;
  static constexpr bool refuses_abandoned_receive = true;
  ecm& device() { return e; }
  std::size_t buffers_free() const noexcept { return pool.available(); }
  // The function is unplugged from its root port: its transfers fail from now on.
  void fail_device() { dev.detach(port); }
  task<void> inject(std::span<const std::byte> frame) {
    fn.to_host.emplace_back(frame.begin(), frame.end());
    co_return;
  }
  task<std::size_t> capture(std::span<std::byte> out) {
    for (int i = 0; i < 1000 && fn.from_host.empty(); ++i)
      co_await ex.sleep_for(time::milliseconds(1));
    if (fn.from_host.empty())
      co_return 0;
    auto x = fn.from_host.front();
    fn.from_host.erase(fn.from_host.begin());
    std::memcpy(out.data(), x.data(), x.size());
    co_return x.size();
  }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return fixture::run(std::move(t)); }

  usb::testing::bytes frame(std::size_t n, std::uint8_t k) {
    usb::testing::bytes b(n);
    for (std::size_t i = 0; i < n; ++i)
      b[i] = static_cast<std::byte>(k + i);
    return b;
  }
  // A send; a thrown failure (decision 0096) is a refusal here.
  bool send(std::size_t n, std::uint8_t k) {
    lease out = pool.try_acquire();
    auto b = frame(n, k);
    std::memcpy(out.append(static_cast<std::uint32_t>(n)).data(), b.data(), n);
    bool sent = false;
    (void)io::testing::caught_from([&] { sent = e.try_transmit(std::move(out)).has_value(); });
    return sent;
  }
  // One receive; a thrown failure (decision 0096) comes back as its code, its lease released.
  static task<void> receive_into(ecm& e, lease buffer, io::cancel_token t,
                                 io::completion<std::size_t>& out) {
    io::testing::caught thrown;
    co_await io::testing::receive_caught(e, std::move(buffer), &out, &thrown, t);
    if (thrown.kind != io::testing::thrown::none)
      out = {std::unexpected(thrown.code), {}};
  }
  io::completion<std::size_t> receive_now(time::duration limit = time::milliseconds(50)) {
    io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
    io::cancel_source src;
    exec::executor::deadline dl(ex, src, ex.now() + limit);
    REQUIRE(fixture::run(receive_into(e, pool.try_acquire(), src.token(), out)));
    return out;
  }
};

} // namespace xt
