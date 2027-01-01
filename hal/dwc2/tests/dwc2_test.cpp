// The DWC2 host driver against its register model (sim_dwc2.hpp) with the simulated CDC-ECM
// function behind it: initialization and its failures, the root port, enumeration and the
// ECM driver over it (the shared packet contract), data toggles across every transfer
// shape, unaligned buffers through the bounce buffers, cancellation, port loss, device
// errors, DMA refusals, channel exhaustion and shutdown with transfers in flight. Every
// fixture checks on destruction that the model saw no access the hardware would refuse,
// no broken device rule and no toggle out of step, and that every mapping was given back.
#include <vtr/coro/detached.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/dwc2/testing/sim_dwc2.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/testing/packet_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/cdc_ecm.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/recovery.hpp>

#include <cstring>

using namespace vtr;
using dwc2::testing::host_dma;
using dwc2::testing::sim_dwc2;
using usb::testing::ecm_model;

namespace {

using model_bus = sim_dwc2::space::bus_type;
using driver = dwc2::host<model_bus, host_dma>;
using ecm = usb::cdc::ecm_device<driver, exec::executor, 8>;

struct fixture {
  explicit fixture(sim_dwc2::options mo = {}, ecm_model::options eo = {}, bool start = true)
      : dev(dma, mo), fn(eo) {
    dev.attach(&fn);
    if (start) {
      auto r = drv.init(dev.bus(), dma);
      ok = r.has_value();
      if (!ok)
        err = r.error();
    }
  }
  ~fixture() {
    drv.shutdown();
    for (const char* v : dev.violations)
      std::fprintf(stderr, "  driver broke a device rule: %s\n", v);
    CHECK(dev.violations.empty());
    if (dev.s.faults() != 0)
      std::fprintf(stderr, "  register fault at 0x%x (kind %d, write %d)\n",
                   dev.s.first_fault().offset, static_cast<int>(dev.s.first_fault().kind),
                   static_cast<int>(dev.s.first_fault().write));
    CHECK_EQ(dev.s.faults(), 0u);
    CHECK_EQ(dev.toggle_mismatches, 0u);
    CHECK_EQ(dma.mismatched, 0);
    CHECK_EQ(dma.live, 0);
  }
  fixture(const fixture&) = delete;
  fixture& operator=(const fixture&) = delete;

  host_dma dma;
  sim_dwc2 dev;
  ecm_model fn;
  driver drv;
  bool ok = false;
  dwc2::init_error err{};
  sim::world w;
  sim::virtual_clock clock{w};
  exec::executor ex{time::clock_ref(clock)};
  fixed_buffer_pool<2048, 32> pool;

  // Runs until `t` finishes; false on a stall, after `limit` of virtual time or after
  // `max_spins` turns of the loop (a spin).
  bool run(task<void> t, time::duration limit = time::seconds(60), int max_spins = 2'000'000) {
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
      bool progress = dev.step();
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
};

task<void> bring_up(fixture& f, usb::device& d, io::result<void>& out) {
  auto s = co_await usb::reset_root_port(f.drv, f.ex, {});
  if (!s) {
    out = std::unexpected(s.error());
    co_return;
  }
  lease scratch = f.pool.try_acquire();
  out = co_await usb::enumerate(f.drv, f.ex, *s, 1, scratch, d, {});
}

task<void> bring_up_ecm(fixture& f, usb::device& d, ecm& e, io::result<void>& out) {
  co_await bring_up(f, d, out);
  if (!out)
    co_return;
  lease buf = f.pool.try_acquire();
  std::optional<usb::cdc::ecm_function> fn;
  for (std::uint8_t i = 0; i < d.descriptor.configurations && !fn; ++i)
    if (co_await usb::read_configuration(f.drv, f.ex, d, i, buf, {}))
      fn = usb::cdc::find_ecm(buf.bytes());
  if (!fn) {
    out = std::unexpected(io::error::unsupported);
    co_return;
  }
  out = co_await e.start(d, *fn, std::move(buf), {});
}

struct ecm_fixture : fixture {
  explicit ecm_fixture(ecm_model::options eo = {}) : fixture({}, eo), e(drv, ex) {
    REQUIRE(ok);
    io::result<void> r = std::unexpected(io::error::closed);
    up = run(bring_up_ecm(*this, d, e, r)) && r.has_value();
  }
  usb::device d;
  ecm e;
  bool up = false;

  using device_type = ecm;
  // ECM's frame limit is wMaxSegmentSize, tag or not.
  static constexpr bool refuses_vlan_tag = true;
  static constexpr bool refuses_abandoned_receive = true;
  ecm& device() { return e; }
  std::size_t buffers_free() const noexcept { return pool.available(); }
  // The function is unplugged from the root port: its transfers fail from now on.
  void fail_device() { dev.detach(); }
  task<void> inject(std::span<const std::byte> frame) {
    fn.to_host.emplace_back(frame.begin(), frame.end());
    co_return;
  }
  task<std::size_t> capture(std::span<std::byte> out) {
    for (int i = 0; i < 1000 && fn.from_host.empty(); ++i)
      co_await ex.sleep_for(time::milliseconds(1));
    if (fn.from_host.empty())
      co_return 0;
    auto f = fn.from_host.front();
    fn.from_host.erase(fn.from_host.begin());
    std::memcpy(out.data(), f.data(), f.size());
    co_return f.size();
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
  bool send(std::size_t n, std::uint8_t k, std::uint32_t headroom = 0) {
    lease out = pool.try_acquire(headroom);
    auto b = frame(n, k);
    std::memcpy(out.append(static_cast<std::uint32_t>(n)).data(), b.data(), n);
    bool sent = false;
    (void)io::testing::caught_from([&] { sent = e.try_transmit(std::move(out)).has_value(); });
    return sent;
  }
  void settle(time::duration span = time::milliseconds(30)) {
    REQUIRE(fixture::run(sleep(ex, span)));
  }
  static task<void> sleep(exec::executor& ex, time::duration span) { co_await ex.sleep_for(span); }
  // One receive; a thrown failure (decision 0096) comes back as its code, its lease released.
  static task<void> receive_into(ecm& e, lease buffer, io::cancel_token t,
                                 io::completion<std::size_t>& out) {
    io::testing::caught thrown;
    co_await io::testing::receive_caught(e, std::move(buffer), &out, &thrown, t);
    if (thrown.kind != io::testing::thrown::none)
      out = {std::unexpected(thrown.code), {}};
  }
  io::completion<std::size_t> receive_now(time::duration limit = time::milliseconds(50),
                                          std::uint32_t headroom = 0) {
    io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
    io::cancel_source src;
    exec::executor::deadline dl(ex, src, ex.now() + limit);
    REQUIRE(fixture::run(receive_into(e, pool.try_acquire(headroom), src.token(), out)));
    return out;
  }
};

// --- initialization ------------------------------------------------------------------------

TEST_CASE("dwc2: each error of init has words") {
  using dwc2::init_error;
  CHECK_EQ(testing::error_text_fault(init_error::no_device, init_error::no_memory), "");
}

TEST_CASE("dwc2: init brings the core up as a host with DMA and its interrupts") {
  fixture f;
  REQUIRE(f.ok);
  CHECK_EQ(f.drv.channels(), 8u);
  const auto ahb = f.dev.s.peek(dwc2::reg::gahbcfg::offset);
  CHECK((ahb & dwc2::bits::gahbcfg_dma_en) != 0);
  CHECK((ahb & dwc2::bits::gahbcfg_glbl_intr_en) != 0);
  CHECK_EQ(ahb & 0x1eu, 1u << 4); // the BCM2835: wait for memory, bursts of 4
  CHECK((f.dev.s.peek(dwc2::reg::gusbcfg::offset) & dwc2::bits::gusbcfg_force_host) != 0);
  CHECK_EQ(f.dev.s.peek(dwc2::reg::gintmsk::offset),
           dwc2::bits::gintsts_hchint | dwc2::bits::gintsts_prtint);
  CHECK((f.dev.port_register() & dwc2::bits::hprt0_pwr) != 0);
  CHECK(f.dev.irq()); // the attach is pending as a port change
  f.drv.poll();
  CHECK(!f.dev.irq()); // poll acknowledged it
}

TEST_CASE("dwc2: init refuses a core that is not a DWC2, or has no internal DMA") {
  sim_dwc2::options o;
  o.snpsid = 0x12345678;
  fixture a(o);
  CHECK(!a.ok);
  CHECK(a.err == dwc2::init_error::no_device);
  sim_dwc2::options e;
  e.external_dma = true;
  fixture b(e);
  CHECK(!b.ok);
  CHECK(b.err == dwc2::init_error::unsupported);
}

TEST_CASE("dwc2: init gives up on a reset that never finishes, or a mode that never switches") {
  sim_dwc2::options o;
  o.reset_sticks = true;
  fixture a(o);
  CHECK(!a.ok);
  CHECK(a.err == dwc2::init_error::reset_timeout);
  sim_dwc2::options m;
  m.mode_sticks = true;
  fixture b(m);
  CHECK(!b.ok);
  CHECK(b.err == dwc2::init_error::mode_timeout);
}

TEST_CASE("dwc2: init refuses channel buffers the domain cannot map") {
  fixture f({}, {}, false);
  f.dma.capacity = 0;
  const auto r = f.drv.init(f.dev.bus(), f.dma);
  CHECK(!r && r.error() == dwc2::init_error::no_memory);
}

// --- port and enumeration -------------------------------------------------------------------

TEST_CASE("dwc2: the root port reports the device and is enabled by a reset") {
  fixture f;
  REQUIRE(f.ok);
  auto p = f.drv.port();
  CHECK(p.connected);
  CHECK(!p.enabled);
  usb::device d;
  io::result<void> r = std::unexpected(io::error::closed);
  REQUIRE(f.run(bring_up(f, d, r)));
  REQUIRE(r.has_value());
  p = f.drv.port();
  CHECK(p.enabled);
  CHECK(p.speed == usb::speed::full);
  CHECK_EQ(f.fn.address, 1);
  CHECK_EQ(d.descriptor.vendor, 0x0525);
}

TEST_CASE("dwc2: ECM comes up over the controller and passes the packet contract") {
  for (const char* name : io::testing::packet_case_names) {
    ecm_fixture f;
    REQUIRE(f.up);
    const auto r = io::testing::run_packet_case(f, name);
    if (!r.ok())
      std::fprintf(stderr, "  %s: %s\n", r.suite_case, r.expr);
    CHECK(r.ok());
  }
}

TEST_CASE("dwc2: data toggles stay in step across every frame size") {
  ecm_fixture f;
  REQUIRE(f.up);
  // Sizes around whole packets (ZLPs after 64 k), one packet, and full frames: odd and
  // even packet counts each way.
  const std::size_t sizes[] = {14, 63, 64, 65, 127, 128, 129, 1000, 1472, 1514};
  for (std::size_t n : sizes)
    f.fn.to_host.push_back(f.frame(n, static_cast<std::uint8_t>(n)));
  for (std::size_t n : sizes) {
    auto r = f.receive_now();
    REQUIRE(r.status.has_value());
    CHECK_EQ(*r.status, n);
    CHECK_EQ(std::to_integer<std::size_t>(r.buffer.bytes()[0]), n & 0xff);
    REQUIRE(f.send(n, 1));
    f.settle(time::milliseconds(5));
  }
  f.settle();
  REQUIRE(f.fn.from_host.size() == std::size(sizes));
  for (std::size_t i = 0; i < std::size(sizes); ++i)
    CHECK_EQ(f.fn.from_host[i].size(), sizes[i]);
  CHECK_EQ(f.dev.toggle_mismatches, 0u);
}

task<void> one(driver& h, usb::pipe& p, lease l, io::cancel_token t,
               io::completion<std::size_t>& o) {
  o = co_await usb::submit(h, p, std::move(l), t);
}

TEST_CASE("dwc2: unaligned buffers go through the bounce buffer both ways") {
  fixture f;
  REQUIRE(f.ok);
  usb::device d;
  io::result<void> up = std::unexpected(io::error::closed);
  REQUIRE(f.run(bring_up(f, d, up)));
  REQUIRE(up.has_value());
  f.fn.configuration = 2; // the data interface on, as ecm_device::start leaves it
  f.fn.alternates[1] = 1;
  usb::pipe in{1, 2, usb::direction::in, usb::transfer_type::bulk, 64, 0, usb::speed::full};
  usb::pipe out{1, 2, usb::direction::out, usb::transfer_type::bulk, 64, 0, usb::speed::full};
  usb::testing::bytes frame(100);
  for (std::size_t i = 0; i < frame.size(); ++i)
    frame[i] = static_cast<std::byte>(7 + i);
  lease l = f.pool.try_acquire(2); // starts 2 bytes into the buffer
  std::memcpy(l.append(100).data(), frame.data(), 100);
  io::completion<std::size_t> r{};
  REQUIRE(f.run(one(f.drv, out, std::move(l), {}, r)));
  REQUIRE(r.status.has_value());
  REQUIRE(f.fn.from_host.size() == 1u);
  CHECK(f.fn.from_host[0] == frame);
  f.fn.to_host.push_back(frame);
  l = f.pool.try_acquire(2);
  l.append(1); // and one byte already in it: the IN lands at offset 3
  REQUIRE(f.run(one(f.drv, in, std::move(l), {}, r)));
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 100u);
  REQUIRE(r.buffer.size() == 101u);
  CHECK(std::memcmp(r.buffer.bytes().data() + 1, frame.data(), 100) == 0);
  CHECK_EQ(f.drv.stats().bounced, 2u);
  CHECK_EQ(f.dev.toggle_mismatches, 0u);
}

TEST_CASE("dwc2: a receive after bytes a lease holds keeps them on a domain that is not coherent") {
  fixture f;
  REQUIRE(f.ok);
  f.dma.bounce = true;
  usb::device d;
  io::result<void> up = std::unexpected(io::error::closed);
  REQUIRE(f.run(bring_up(f, d, up)));
  REQUIRE(up.has_value());
  f.fn.configuration = 2;
  f.fn.alternates[1] = 1;
  usb::pipe in{1, 2, usb::direction::in, usb::transfer_type::bulk, 64, 0, usb::speed::full};
  f.fn.to_host.emplace_back(20, std::byte{0x22});
  lease held = f.pool.try_acquire();
  std::memset(held.append(20).data(), 0x11, 20);
  io::completion<std::size_t> r{};
  REQUIRE(f.run(one(f.drv, in, std::move(held), {}, r)));
  REQUIRE(r.status.has_value());
  REQUIRE(r.buffer.size() == 40u);
  CHECK(r.buffer.bytes()[0] == std::byte{0x11} && r.buffer.bytes()[19] == std::byte{0x11});
  CHECK(r.buffer.bytes()[20] == std::byte{0x22} && r.buffer.bytes()[39] == std::byte{0x22});
  CHECK_EQ(f.drv.stats().bounced, 0u); // not through the driver's own bounce buffer
}

TEST_CASE("dwc2: a canceled receive halts its channel and gives the buffer back") {
  ecm_fixture f;
  REQUIRE(f.up);
  // Idle channels hold a sentinel, so only the parked channel can read 0 below.
  for (unsigned c = 0; c < 8; ++c) {
    f.dev.s.poke(dwc2::reg::channel(c, dwc2::reg::hctsiz), 0x5a5a);
    f.dev.s.poke(dwc2::reg::channel(c, dwc2::reg::hcdma), 0x5a5a0000);
  }
  auto r = f.receive_now(time::milliseconds(20)); // nothing comes
  CHECK(!r.status && r.status.error() == io::error::canceled);
  CHECK(!r.buffer.empty());
  CHECK_EQ(f.drv.running(), 0u);
  CHECK_EQ(f.drv.stats().cancels, 1u);
  CHECK_EQ(f.dev.halts_by_disable, 1u);
  // The channel was left pointing at nothing (park): a stale request moves no data.
  bool parked = false;
  for (unsigned c = 0; c < 8; ++c)
    parked |= f.dev.s.peek(dwc2::reg::channel(c, dwc2::reg::hctsiz)) == 0 &&
              f.dev.s.peek(dwc2::reg::channel(c, dwc2::reg::hcdma)) == 0;
  CHECK(parked);
  // And the device still delivers afterwards.
  f.fn.to_host.push_back(f.frame(80, 3));
  r = f.receive_now();
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 80u);
}

task<void> detach_later(fixture& f) {
  co_await f.ex.sleep_for(time::milliseconds(5));
  f.dev.detach();
}

task<void> receive_while_detached(ecm_fixture& f, io::completion<std::size_t>& r) {
  co_await when_all(ecm_fixture::receive_into(f.e, f.pool.try_acquire(), {}, r), detach_later(f));
}

TEST_CASE("dwc2: a detached device fails running transfers with not_connected") {
  ecm_fixture f;
  REQUIRE(f.up);
  io::completion<std::size_t> r{};
  REQUIRE(f.fixture::run(receive_while_detached(f, r)));
  CHECK(!r.status && r.status.error() == io::error::not_connected);
  CHECK_EQ(f.drv.stats().port_losses, 1u);
  CHECK(!f.drv.port().connected);
  // New transfers fail at once: the port is gone.
  r = f.receive_now();
  CHECK(!r.status && r.status.error() == io::error::not_connected);
}

TEST_CASE("dwc2: device errors map to transfer errors") {
  ecm_fixture f;
  REQUIRE(f.up);
  f.fn.stall_bulk_in = true;
  auto r = f.receive_now();
  CHECK(!r.status && r.status.error() == io::error::unsupported);
  // The stall, the ECM driver's CLEAR_FEATURE(ENDPOINT_HALT), the stall again.
  CHECK_EQ(f.drv.stats().stalls, 2u);
  CHECK_EQ(f.e.stats().halts, 1u);
  f.fn.stall_bulk_in = false;
  f.dev.xacterr_next = 1;
  f.fn.to_host.push_back(f.frame(80, 3));
  r = f.receive_now();
  CHECK(!r.status && r.status.error() == io::error::io_failure);
  CHECK_EQ(f.drv.stats().transaction_errors, 1u);
  // Neither moved a packet: the toggles are still in step, and the frame still comes.
  r = f.receive_now();
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 80u);
}

TEST_CASE("dwc2: an interrupt endpoint's NAK ends the transfer with timed_out") {
  ecm_fixture f;
  REQUIRE(f.up);
  usb::pipe irq{1, 1, usb::direction::in, usb::transfer_type::interrupt, 16, 5, usb::speed::full};
  io::completion<std::size_t> r{};
  REQUIRE(f.fixture::run(one(f.drv, irq, f.pool.try_acquire(), {}, r)));
  CHECK(!r.status && r.status.error() == io::error::timed_out);
  CHECK_EQ(f.drv.stats().naks, 1u);
  f.fn.notify_connection(true);
  REQUIRE(f.fixture::run(one(f.drv, irq, f.pool.try_acquire(), {}, r)));
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 8u);
}

TEST_CASE("dwc2: a buffer the domain refuses fails the transfer with no_buffer_space") {
  ecm_fixture f;
  REQUIRE(f.up);
  f.dma.capacity = f.dma.live; // nothing more maps
  REQUIRE(f.send(100, 1));
  f.settle();
  CHECK_EQ(f.e.stats().tx_errors, 1u);
  CHECK_EQ(f.drv.stats().dma_map_failures, 1u);
  CHECK(f.fn.from_host.empty());
  f.dma.capacity = -1;
  REQUIRE(f.send(100, 1));
  f.settle();
  CHECK_EQ(f.fn.from_host.size(), 1u);
}

task<void> stop_when_full(fixture& f, io::cancel_source& stop) {
  co_await f.ex.sleep_for(time::milliseconds(10));
  CHECK_EQ(f.drv.running(), 8u); // every channel busy, the ninth waiting
  stop.request_cancel();
}

task<void> nine_receives(fixture& f, std::array<usb::pipe, 9>& pipes, io::cancel_source& stop,
                         std::array<io::completion<std::size_t>, 9>& r) {
  co_await when_all(one(f.drv, pipes[0], f.pool.try_acquire(), stop.token(), r[0]),
                    one(f.drv, pipes[1], f.pool.try_acquire(), stop.token(), r[1]),
                    one(f.drv, pipes[2], f.pool.try_acquire(), stop.token(), r[2]),
                    one(f.drv, pipes[3], f.pool.try_acquire(), stop.token(), r[3]),
                    one(f.drv, pipes[4], f.pool.try_acquire(), stop.token(), r[4]),
                    one(f.drv, pipes[5], f.pool.try_acquire(), stop.token(), r[5]),
                    one(f.drv, pipes[6], f.pool.try_acquire(), stop.token(), r[6]),
                    one(f.drv, pipes[7], f.pool.try_acquire(), stop.token(), r[7]),
                    one(f.drv, pipes[8], f.pool.try_acquire(), stop.token(), r[8]),
                    stop_when_full(f, stop));
}

TEST_CASE("dwc2: transfers past the channel count wait for a channel") {
  ecm_fixture f;
  REQUIRE(f.up);
  // Nine bulk INs on nine pipes (the model's function NAKs endpoints it lacks... the ECM
  // function stalls them, so use the one real endpoint with separate pipe objects: the
  // queue serialises one pipe, so distinct pipes are what fill the channels).
  std::array<usb::pipe, 9> pipes{};
  for (auto& p : pipes)
    p = usb::pipe{1, 2, usb::direction::in, usb::transfer_type::bulk, 64, 0, usb::speed::full};
  std::array<io::completion<std::size_t>, 9> r{};
  io::cancel_source stop;
  REQUIRE(f.fixture::run(nine_receives(f, pipes, stop, r)));
  for (auto& c : r)
    CHECK(!c.status && c.status.error() == io::error::canceled);
  CHECK_EQ(f.dev.max_enabled, 8u);
  CHECK_EQ(f.drv.running(), 0u);
}

TEST_CASE("dwc2: shutdown with transfers in flight fails them and returns every mapping") {
  ecm_fixture f;
  REQUIRE(f.up);
  io::completion<std::size_t> r{};
  bool done = false;
  struct hook_t : detached_hook {
    bool* done;
  } hook;
  hook.done = &done;
  hook.on_done = [](detached_hook* h) noexcept { *static_cast<hook_t*>(h)->done = true; };
  start_detached(ecm_fixture::receive_into(f.e, f.pool.try_acquire(), {}, r), &hook);
  for (int i = 0; i < 20; ++i) {
    f.dev.step();
    f.drv.poll();
  }
  CHECK_EQ(f.drv.running(), 1u);
  f.drv.shutdown();
  CHECK(done);
  CHECK(!r.status && r.status.error() == io::error::closed);
  CHECK_EQ(f.dma.live, 0);
  CHECK(!f.drv.ready());
}

// A transfer started by hand, so a test can order the driver's polls and the model's
// steps itself (fixture::run interleaves them).
struct watch : detached_hook {
  bool done = false;
};
void launch(task<void> t, watch& w) {
  w.on_done = [](detached_hook* h) noexcept { static_cast<watch*>(h)->done = true; };
  start_detached(std::move(t), &w);
}

// The function's data interface on, as ecm_device::start leaves it, with bulk pipes.
struct manual_fixture : fixture {
  manual_fixture() {
    REQUIRE(ok);
    io::result<void> r = std::unexpected(io::error::closed);
    REQUIRE(run(bring_up(*this, d, r)));
    REQUIRE(r.has_value());
    fn.configuration = 2;
    fn.alternates[1] = 1;
    fn.to_host.push_back(usb::testing::bytes(100, std::byte{0x42})); // two packets
  }
  usb::device d;
  usb::pipe in{1, 2, usb::direction::in, usb::transfer_type::bulk, 64, 0, usb::speed::full};
};

TEST_CASE("dwc2: a port lost after a transfer completed halts no channel that stopped") {
  manual_fixture f;
  io::completion<std::size_t> r{};
  watch w;
  launch(one(f.drv, f.in, f.pool.try_acquire(), {}, r), w);
  f.drv.poll(); // the channel starts
  for (int i = 0; i < 16 && !f.dev.irq(); ++i)
    f.dev.step();
  REQUIRE(f.dev.irq()); // completed and halted, not yet serviced
  f.dev.detach();       // and the port goes before the driver looks
  for (int i = 0; i < 16 && !w.done; ++i) {
    f.drv.poll();
    f.ex.run_ready(64);
  }
  REQUIRE(w.done);
  CHECK(!r.status && r.status.error() == io::error::not_connected);
  CHECK_EQ(f.dev.halts_by_disable, 0u);
  CHECK(f.dev.violations.empty()); // no CHDIS on the stopped channel
}

TEST_CASE("dwc2: a receive that completes as it is canceled delivers its data") {
  manual_fixture f;
  f.dev.finish_on_disable = 8;
  io::completion<std::size_t> r{};
  io::cancel_source src;
  watch w;
  launch(one(f.drv, f.in, f.pool.try_acquire(), src.token(), r), w);
  f.drv.poll();          // the channel starts
  REQUIRE(f.dev.step()); // the first packet moves
  src.request_cancel();  // the driver disables the channel; the core finishes first
  for (int i = 0; i < 16 && !w.done; ++i) {
    f.drv.poll();
    f.ex.run_ready(64);
  }
  REQUIRE(w.done);
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 100u);
  CHECK_EQ(r.buffer.size(), 100u);
  CHECK_EQ(f.drv.stats().cancels, 0u);
  CHECK(f.fn.to_host.empty());
}

// A bulk OUT of `bytes` driven by hand.
struct out_transfer : usb::transfer {
  out_transfer(manual_fixture& f, usb::pipe& out, std::uint32_t bytes) {
    p = &out;
    buffer = f.pool.try_acquire();
    std::memset(buffer.append(bytes).data(), 1, bytes);
    token = stop.token();
    on_complete = [](usb::transfer& t) noexcept { static_cast<out_transfer&>(t).done = true; };
  }
  io::cancel_source stop;
  bool done = false;
};

TEST_CASE("dwc2: a failed OUT says whether the device took none of it") {
  enum class fault : std::uint8_t { nak, stall, bus_error, no_mapping };
  struct outcome {
    bool some; // a packet taken before the fault
    fault what;
    bool untouched;
  };
  for (const outcome& x :
       {outcome{false, fault::nak, true}, outcome{true, fault::nak, false},
        outcome{false, fault::stall, true}, outcome{true, fault::stall, false},
        outcome{false, fault::bus_error, false}, outcome{false, fault::no_mapping, true}}) {
    manual_fixture f;
    usb::pipe out{1, 2, usb::direction::out, usb::transfer_type::bulk, 64, 0, usb::speed::full};
    out_transfer t(f, out, 200);
    f.dma.capacity = x.what == fault::no_mapping ? 0 : -1;
    f.drv.submit(t);
    f.drv.poll(); // the channel starts
    if (x.some)
      REQUIRE(f.dev.step());
    f.fn.nak_bulk_out = x.what == fault::nak;
    f.fn.halted_out = x.what == fault::stall;
    f.dev.xacterr_next = x.what == fault::bus_error ? 1 : 0;
    f.dev.step();
    t.stop.request_cancel();
    for (int i = 0; i < 16 && !t.done; ++i)
      f.drv.poll();
    REQUIRE(t.done);
    REQUIRE(!t.status);
    CHECK_EQ(t.untouched, x.untouched);
    CHECK_EQ(out.toggle, x.some);
    f.dma.capacity = -1;
  }
}

TEST_CASE("dwc2: nothing starts on a pipe whose transfer failed before its completion ran") {
  manual_fixture f;
  usb::pipe out{1, 2, usb::direction::out, usb::transfer_type::bulk, 64, 0, usb::speed::full};
  struct first_send : out_transfer {
    using out_transfer::out_transfer;
    io::cancel_source* behind = nullptr;
  } a(f, out, 100);
  out_transfer b(f, out, 100);
  a.behind = &b.stop;
  a.on_complete = [](usb::transfer& t) noexcept {
    static_cast<first_send&>(t).behind->request_cancel();
  };
  f.fn.nak_bulk_out = true;
  f.drv.submit(a);
  f.drv.submit(b);
  f.drv.poll();
  const auto stages = f.drv.stats().stages;
  a.stop.request_cancel();
  for (int i = 0; i < 16 && !b.done; ++i)
    f.drv.poll();
  REQUIRE(b.done);
  CHECK_EQ(f.drv.stats().stages, stages);
  CHECK(b.untouched);
}

TEST_CASE("dwc2: a halt on an idle channel is counted and ignored") {
  fixture f;
  REQUIRE(f.ok);
  f.drv.poll();
  f.dev.s.raise(dwc2::reg::channel(3, dwc2::reg::hcint), dwc2::bits::hcint_chhltd);
  f.dev.s.poke(dwc2::reg::channel(3, dwc2::reg::hcintmsk), dwc2::bits::hcint_chhltd);
  f.dev.s.poke(dwc2::reg::haintmsk::offset, 1u << 3);
  CHECK(f.drv.poll());
  CHECK_EQ(f.drv.stats().stray_halts, 1u);
  CHECK(!f.dev.irq());
}

// Review P13BU-3: rpi.cpp's sequence (init, then reset_root_port at once). A device that
// connects 100 ms after the port is powered (USB 2.0 7.1.7.3: the host waits for the
// connect and a 100 ms debounce) is never enumerated: the root port reset finds no device
// and the composition gives up.
task<void> attach_later(fixture& f, time::duration after) {
  co_await f.ex.sleep_for(after);
  f.dev.attach(&f.fn);
}
task<void> rpi_bring_up(fixture& f, usb::device& d, io::result<void>& out) {
  auto s = co_await usb::reset_root_port(f.drv, f.ex, {});
  if (!s) {
    out = std::unexpected(s.error());
    co_return;
  }
  lease scratch = f.pool.try_acquire();
  out = co_await usb::enumerate(f.drv, f.ex, *s, 1, scratch, d, {});
}
task<void> late_device(fixture& f, usb::device& d, io::result<void>& out) {
  co_await when_all(attach_later(f, time::milliseconds(100)), rpi_bring_up(f, d, out));
}

TEST_CASE("dwc2: review P13BU-3 a device that connects after power-on is enumerated") {
  fixture f({}, {}, false);
  f.dev.detach(); // not yet connected when the port is powered
  REQUIRE(f.drv.init(f.dev.bus(), f.dma).has_value());
  usb::device d;
  io::result<void> r = std::unexpected(io::error::closed);
  REQUIRE(f.run(late_device(f, d, r)));
  if (!r)
    std::fprintf(stderr, "  bring-up failed: %d\n", static_cast<int>(r.error()));
  CHECK(r.has_value());
}

TEST_CASE("dwc2: what a device sent is in memory when its transfer completes, on each chip's bus") {
  // The BCM2835's bus waits for memory only when it is told to; another has a burst type in
  // the same bits.
  struct chip {
    bool bcm2835;
    std::uint32_t burst;
    bool whole;
  };
  for (const chip on : {chip{true, dwc2::bits::gahbcfg_bcm2835_wait, true},
                        chip{true, dwc2::bits::gahbcfg_hbstlen_incr4, false},
                        chip{false, dwc2::bits::gahbcfg_hbstlen_incr4, true}}) {
    fixture f({.bcm2835_bus = on.bcm2835}, {}, false);
    REQUIRE(f.drv.init(f.dev.bus(), f.dma, on.burst).has_value());
    CHECK_EQ(f.dev.s.peek(dwc2::reg::gahbcfg::offset) & 0x1eu, on.burst);
    usb::device d;
    io::result<void> r = std::unexpected(io::error::closed);
    REQUIRE(f.run(rpi_bring_up(f, d, r)));
    CHECK_EQ(r.has_value(), on.whole);
  }
}

// Review P13BU-6: a control IN data stage is programmed as whole packets; a device that
// answers past wLength (inside that last packet) is reported as success with more bytes
// than were asked for, not as babble (host.hpp: the data stage is setup.length bytes).
TEST_CASE("dwc2: review P13BU-6 a control IN reports at most wLength bytes") {
  fixture f;
  REQUIRE(f.ok);
  usb::device d;
  io::result<void> up = std::unexpected(io::error::closed);
  REQUIRE(f.run(bring_up(f, d, up)));
  REQUIRE(up.has_value());
  f.dev.ignore_wlength = true;
  usb::pipe& ep0 = d.ep0;
  io::completion<std::size_t> c{};
  auto ctl = [](driver& h, usb::pipe& p, lease l, io::completion<std::size_t>& o) -> task<void> {
    o = co_await usb::submit(h, p, usb::get_descriptor(usb::descriptor::configuration, 1, 9),
                             std::move(l));
  };
  REQUIRE(f.run(ctl(f.drv, ep0, f.pool.try_acquire(), c)));
  REQUIRE(c.status.has_value());
  CHECK_EQ(*c.status, 9u);
  CHECK_EQ(c.buffer.size(), 9u);
  CHECK_EQ(f.drv.stats().control_overruns, 1u);
}

// Review P13BU-7: host.hpp says an IN reads up to the lease's spare room in whole packets;
// a lease past 1023 packets is refused with invalid_argument instead of being capped.
TEST_CASE("dwc2: review P13BU-7 a bulk IN into a large lease is capped, not refused") {
  ecm_fixture f;
  REQUIRE(f.up);
  static fixed_buffer_pool<70000, 1> big;
  f.fn.to_host.push_back(f.frame(100, 5));
  usb::pipe in{1, 2, usb::direction::in, usb::transfer_type::bulk, 64, 0, usb::speed::full};
  io::completion<std::size_t> r{};
  REQUIRE(f.fixture::run(one(f.drv, in, big.try_acquire(), {}, r)));
  if (!r.status)
    std::fprintf(stderr, "  bulk IN failed: %d\n", static_cast<int>(r.status.error()));
  CHECK(r.status.has_value());
}

// Review P13BU-4 over the controller: a halted bulk IN is cleared and the pipe restarts at
// DATA0, as the device does (the model checks every packet's PID).
TEST_CASE("dwc2: a halted bulk IN is cleared and its toggle restarts at DATA0") {
  ecm_fixture f;
  REQUIRE(f.up);
  f.fn.to_host.push_back(f.frame(20, 1)); // one packet: DATA1 is next
  auto r = f.receive_now();
  REQUIRE(r.status.has_value());
  f.fn.halted_in = true;
  f.fn.to_host.push_back(f.frame(30, 2));
  r = f.receive_now();
  REQUIRE(r.status.has_value());
  CHECK_EQ(*r.status, 30u);
  CHECK_EQ(f.fn.halts_cleared, 1u);
  CHECK_EQ(f.e.stats().halts, 1u);
  CHECK_EQ(f.dev.toggle_mismatches, 0u);
}

TEST_CASE("dwc2: a halted bulk OUT is cleared and the next send starts at DATA0") {
  ecm_fixture f;
  REQUIRE(f.up);
  REQUIRE(f.send(20, 1)); // one packet: DATA1 is next
  f.settle();
  f.fn.halted_out = true;
  REQUIRE(f.send(20, 2)); // stalls; the halt is cleared
  f.settle();
  CHECK_EQ(f.fn.halts_cleared, 1u);
  REQUIRE(f.send(30, 3));
  f.settle();
  REQUIRE(f.fn.from_host.size() == 2u);
  CHECK_EQ(f.fn.from_host[1].size(), 30u);
  CHECK_EQ(f.dev.toggle_mismatches, 0u);
}

// Review P13BU-9: a channel that never reports its halt after the port went away is given
// up (no transaction runs on a lost port), and not used again while it reads enabled.
TEST_CASE("dwc2: review P13BU-9 a lost port does not wait for a halt that never comes") {
  ecm_fixture f;
  REQUIRE(f.up);
  io::completion<std::size_t> r{};
  watch w;
  launch(ecm_fixture::receive_into(f.e, f.pool.try_acquire(), {}, r), w);
  f.drv.poll(); // the receive's channel starts
  unsigned busy = sim_dwc2::channels;
  for (unsigned c = 0; c < sim_dwc2::channels; ++c)
    if (f.dev.enabled(c))
      busy = c;
  REQUIRE(busy < sim_dwc2::channels);
  f.dev.frozen = 1u << busy; // the core never halts it
  f.dev.detach();
  for (int i = 0; i < 16 && !w.done; ++i) {
    f.drv.poll();
    f.ex.run_ready(64);
  }
  REQUIRE(w.done);
  CHECK(!r.status && r.status.error() == io::error::not_connected);
  CHECK_EQ(f.drv.stats().halt_timeouts, 1u);
  CHECK_EQ(f.dma.live, 0); // the buffer was unmapped and given back
  // The device comes back: enumeration runs on the other channels.
  f.dev.attach(&f.fn);
  usb::device d;
  io::result<void> up = std::unexpected(io::error::closed);
  REQUIRE(f.run(bring_up(f, d, up)));
  CHECK(up.has_value());
  CHECK(f.dev.enabled(busy)); // still frozen, and never enabled again (the model records that)
  f.dev.frozen = 0;
}

// Review P13BU-10: the port disabled with the device still attached (babble or
// overcurrent on silicon) fails running transfers like a detach.
task<void> disable_later(fixture& f) {
  co_await f.ex.sleep_for(time::milliseconds(5));
  f.dev.disable_port();
}
task<void> receive_while_disabled(ecm_fixture& f, io::completion<std::size_t>& r) {
  co_await when_all(ecm_fixture::receive_into(f.e, f.pool.try_acquire(), {}, r), disable_later(f));
}

TEST_CASE("dwc2: review P13BU-10 a port disabled while connected fails running transfers") {
  ecm_fixture f;
  REQUIRE(f.up);
  io::completion<std::size_t> r{};
  REQUIRE(f.fixture::run(receive_while_disabled(f, r)));
  CHECK(!r.status && r.status.error() == io::error::not_connected);
  CHECK_EQ(f.drv.stats().port_losses, 1u);
  CHECK(f.drv.port().connected);
  CHECK(!f.drv.port().enabled);
}

// Review P13BU-15: a low-speed device hears only packets sent with HCCHAR.LSPDDEV.
TEST_CASE("dwc2: a low-speed device on the root port is addressed at low speed") {
  fixture f;
  REQUIRE(f.ok);
  f.fn.speed = usb::speed::low;
  f.fn.max_packet0 = 8;
  f.fn.device_descriptor[7] = std::byte{8};
  usb::device d;
  io::result<void> up = std::unexpected(io::error::closed);
  REQUIRE(f.run(bring_up(f, d, up)));
  REQUIRE(up.has_value());
  CHECK(d.speed == usb::speed::low);
  CHECK_EQ(f.fn.address, 1);
}

// Review P13BU-15: a transfer canceled while it waits for a channel, every channel busy,
// completes at the next poll, not when a channel frees.
task<void> cancel_waiting(fixture& f, io::cancel_source& ninth, io::cancel_source& rest,
                          std::array<io::completion<std::size_t>, 9>& r, bool& early) {
  co_await f.ex.sleep_for(time::milliseconds(10));
  CHECK_EQ(f.drv.running(), 8u);
  ninth.request_cancel();
  co_await f.ex.sleep_for(time::milliseconds(5));
  early = !r[8].status && r[8].status.error() == io::error::canceled && f.drv.running() == 8u;
  rest.request_cancel();
}
task<void> eight_and_one(fixture& f, std::array<usb::pipe, 9>& pipes, io::cancel_source& ninth,
                         io::cancel_source& rest, std::array<io::completion<std::size_t>, 9>& r,
                         bool& early) {
  co_await when_all(one(f.drv, pipes[0], f.pool.try_acquire(), rest.token(), r[0]),
                    one(f.drv, pipes[1], f.pool.try_acquire(), rest.token(), r[1]),
                    one(f.drv, pipes[2], f.pool.try_acquire(), rest.token(), r[2]),
                    one(f.drv, pipes[3], f.pool.try_acquire(), rest.token(), r[3]),
                    one(f.drv, pipes[4], f.pool.try_acquire(), rest.token(), r[4]),
                    one(f.drv, pipes[5], f.pool.try_acquire(), rest.token(), r[5]),
                    one(f.drv, pipes[6], f.pool.try_acquire(), rest.token(), r[6]),
                    one(f.drv, pipes[7], f.pool.try_acquire(), rest.token(), r[7]),
                    one(f.drv, pipes[8], f.pool.try_acquire(), ninth.token(), r[8]),
                    cancel_waiting(f, ninth, rest, r, early));
}

TEST_CASE("dwc2: a transfer canceled while every channel is busy completes at once") {
  ecm_fixture f;
  REQUIRE(f.up);
  std::array<usb::pipe, 9> pipes{};
  for (auto& p : pipes)
    p = usb::pipe{1, 2, usb::direction::in, usb::transfer_type::bulk, 64, 0, usb::speed::full};
  std::array<io::completion<std::size_t>, 9> r{};
  for (auto& c : r)
    c.status = std::unexpected(io::error::closed);
  io::cancel_source ninth, rest;
  bool early = false;
  REQUIRE(f.fixture::run(eight_and_one(f, pipes, ninth, rest, r, early)));
  CHECK(early);
  CHECK_EQ(f.drv.running(), 0u);
}

// --- the transmit deadline (review P13BU-12) and recovery (P13BU-11) --------------------------

task<void> sends_drain(ecm_fixture& f, time::duration limit) {
  const time::instant end = f.ex.now() + limit;
  while (f.e.tx_in_flight() != 0 && f.ex.now() < end)
    co_await f.ex.sleep_for(time::milliseconds(10));
}

TEST_CASE("dwc2: review P13BU-12 sends a function never takes time out and their channel halts") {
  ecm_fixture f;
  REQUIRE(f.up);
  f.fn.nak_bulk_out = true; // the core retries the NAKs for good
  int sent = 0;
  while (sent < 20 && f.send(100, 1))
    ++sent;
  CHECK_EQ(sent, 8);
  // Bounded in turns of the loop: a spin fails the run.
  REQUIRE(f.fixture::run(sends_drain(f, time::seconds(10)), time::seconds(20), 50'000));
  CHECK_EQ(f.e.tx_in_flight(), 0u);
  CHECK_EQ(f.e.stats().tx_timeouts, 8u);
  CHECK_EQ(f.drv.running(), 0u);
  CHECK_EQ(f.dev.halts_by_disable, 1u); // the running send; the waiting ones never started
  CHECK_EQ(f.dma.live, 0);
  CHECK_EQ(f.pool.available(), f.pool.count());
  // The pipe works on, its toggle in step (the fixture checks every PID).
  f.fn.nak_bulk_out = false;
  REQUIRE(f.send(64, 2)); // and its zero-length packet
  REQUIRE(f.send(60, 3));
  f.settle();
  REQUIRE(f.fn.from_host.size() == 2u);
  CHECK_EQ(f.fn.from_host[0].size(), 64u);
  CHECK_EQ(f.fn.from_host[1].size(), 60u);
}

TEST_CASE("dwc2: review P13BU-12 a timed-out send keeps its slot until its channel lets go") {
  ecm_fixture f;
  REQUIRE(f.up);
  f.fn.nak_bulk_out = true;
  f.dev.never_halt = true; // CHDIS ignored: the channel goes on with the buffer
  REQUIRE(f.send(100, 1));
  REQUIRE(f.send(101, 2));
  REQUIRE(f.send(102, 3));
  f.settle(time::seconds(3));
  CHECK_EQ(f.e.stats().tx_timeouts, 2u); // the two waiting for the pipe
  CHECK_EQ(f.e.tx_in_flight(), 1u);      // the running one: the core still has its lease
  CHECK_EQ(f.pool.available(), f.pool.count() - 1);
  CHECK_EQ(f.dma.live, 1);
  f.fn.nak_bulk_out = false; // the function takes it at last: the channel completes
  f.settle();
  CHECK_EQ(f.e.tx_in_flight(), 0u);
  CHECK_EQ(f.pool.available(), f.pool.count());
  CHECK_EQ(f.dma.live, 0);
  f.dev.never_halt = false;
}

task<void> detach_for(ecm& e, time::duration limit, io::result<void>& out) {
  out = co_await e.detach({}, limit);
}
task<void> restart(ecm_fixture& f, io::result<void>& out) {
  lease scratch = f.pool.try_acquire();
  auto fn = co_await usb::cdc::find_function(f.drv, f.ex, f.d, scratch, {});
  if (!fn) {
    out = std::unexpected(fn.error());
    co_return;
  }
  out = co_await f.e.start(f.d, *fn, std::move(scratch), {});
}

TEST_CASE("dwc2: review P13BU-11 a teardown waits for the channel, and no restart before it") {
  ecm_fixture f;
  REQUIRE(f.up);
  f.fn.nak_bulk_out = true;
  f.dev.never_halt = true; // the canceled send's channel goes on with its buffer
  REQUIRE(f.send(100, 1));
  f.settle(time::milliseconds(5));
  io::result<void> r{};
  REQUIRE(f.fixture::run(detach_for(f.e, time::milliseconds(50), r)));
  CHECK(!r && r.error() == io::error::timed_out);
  CHECK_EQ(f.e.in_flight(), 1u);
  CHECK_EQ(f.dma.live, 1); // the core still has the lease mapped
  REQUIRE(f.fixture::run(restart(f, r)));
  CHECK(!r && r.error() == io::error::invalid_argument); // its pipe is still in use
  f.fn.nak_bulk_out = false; // the channel completes: now the teardown ends
  REQUIRE(f.fixture::run(detach_for(f.e, usb::cdc::detach_limit, r)));
  CHECK(r.has_value());
  CHECK_EQ(f.e.in_flight(), 0u);
  CHECK_EQ(f.pool.available(), f.pool.count());
  f.dev.never_halt = false;
  // Enumerated again from the port's reset, the same function comes back up.
  io::result<void> up = std::unexpected(io::error::closed);
  REQUIRE(f.fixture::run(bring_up(f, f.d, up)));
  REQUIRE(up.has_value());
  REQUIRE(f.fixture::run(restart(f, r)));
  CHECK(r.has_value());
  CHECK(f.e.ready());
  REQUIRE(f.send(60, 2));
  f.settle();
  CHECK_EQ(f.fn.from_host.back().size(), 60u);
}

using root = usb::cdc::root_path<driver, exec::executor>;
using supervisor = usb::cdc::ecm_supervisor<ecm, root, exec::executor, fixed_buffer_pool<2048, 32>>;

task<void> first_attempt(supervisor& s, io::result<void>& out) { out = co_await s.attempt({}); }
task<void> unplug_and_back(fixture& f, ecm& e, io::cancel_source& stop,
                           io::completion<std::size_t>& rx) {
  f.fn.nak_bulk_out = true;
  lease l = f.pool.try_acquire();
  std::memset(l.append(100).data(), 1, 100);
  CHECK(e.try_transmit(std::move(l)).has_value());
  co_await f.ex.sleep_for(time::milliseconds(50));
  f.dev.detach(); // mid-transfer
  co_await f.ex.sleep_for(time::milliseconds(1500));
  CHECK(!e.ready());
  f.fn.nak_bulk_out = false;
  f.dev.attach(&f.fn);
  for (int i = 0; i < 1000 && !e.ready(); ++i)
    co_await f.ex.sleep_for(time::milliseconds(10));
  CHECK(e.ready());
  f.fn.to_host.push_back(usb::testing::bytes(80, std::byte{0x42}));
  rx = co_await e.receive(f.pool.try_acquire(), stop.token());
  lease m = f.pool.try_acquire();
  std::memset(m.append(60).data(), 2, 60);
  CHECK(e.try_transmit(std::move(m)).has_value());
  co_await f.ex.sleep_for(time::milliseconds(300));
  stop.request_cancel();
}
task<void> recover_scenario(fixture& f, ecm& e, supervisor& s, io::cancel_source& stop,
                            io::completion<std::size_t>& rx) {
  co_await when_all(s.run(stop.token()), e.run(stop.token()), unplug_and_back(f, e, stop, rx));
}

TEST_CASE("dwc2: review P13BU-11 a function unplugged mid-transfer is enumerated and up again") {
  fixture f;
  REQUIRE(f.ok);
  ecm e(f.drv, f.ex);
  root path(f.drv, f.ex);
  supervisor s(e, path, f.ex, f.pool);
  io::result<void> up = std::unexpected(io::error::closed);
  REQUIRE(f.run(first_attempt(s, up)));
  REQUIRE(up.has_value());
  io::cancel_source stop;
  io::completion<std::size_t> rx{std::unexpected(io::error::closed), {}};
  REQUIRE(f.run(recover_scenario(f, e, s, stop, rx), time::seconds(60), 400'000));
  CHECK_EQ(s.stats().losses, 1u);
  CHECK_EQ(s.stats().recoveries, 1u);
  CHECK(f.drv.stats().port_losses >= 1u);
  REQUIRE(rx.status.has_value());
  CHECK_EQ(*rx.status, 80u);
  rx.buffer.reset();
  REQUIRE(f.fn.from_host.size() == 1u); // the send lost with the device never arrived
  CHECK_EQ(f.fn.from_host[0].size(), 60u);
  CHECK_EQ(e.in_flight(), 0u);
  CHECK_EQ(f.drv.running(), 0u);
  CHECK_EQ(f.pool.available(), f.pool.count());
}

} // namespace
