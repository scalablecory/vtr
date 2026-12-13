// Part of usb_test: the CDC-ECM transmit deadline (review P13BU-12) and recovery after a
// USB loss (P13BU-11: ecm_device::detach and start again, recovery.hpp's supervisor and
// root path, hub_path.hpp) against the simulated host, hub and functions.
//
// The recovery cases run what a composition runs (the supervisor, the notification
// reader, a receive loop with net::receive_loop's rules, a link watcher every 250 ms) in
// virtual time, with a bound on the loop's turns so that a spin fails them.
#include "sim_bench.hpp"

#include <memory>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/usb/hub_path.hpp>
#include <vtr/usb/recovery.hpp>

using namespace usb_tests;

namespace {

// --- transmit deadline (review P13BU-12) ----------------------------------------------------

// Waits (looking every 10 ms, at most `limit`) until no send is in flight.
task<void> sends_drain(exec::executor& ex, const ecm& e, time::duration limit) {
  const time::instant end = ex.now() + limit;
  while (e.tx_in_flight() != 0 && ex.now() < end)
    co_await ex.sleep_for(time::milliseconds(10));
}

TEST_CASE("usb: review P13BU-12 sends a function never takes time out and free their slots") {
  ecm_fixture f;
  REQUIRE(f.ok);
  f.b.fn.nak_bulk_out = true; // every OUT packet NAKed, for good
  const auto t0 = f.b.w.now();
  int sent = 0;
  while (sent < 20 && f.send(100, 1))
    ++sent;
  CHECK_EQ(sent, 8);
  CHECK_EQ(f.e.stats().tx_full, 1u);
  // Bounded in virtual time and in turns of the loop: a spin (work with no timer between)
  // fails the run.
  REQUIRE(f.b.run(sends_drain(f.b.ex, f.e, time::seconds(10)), time::seconds(20), 20'000));
  CHECK_EQ(f.e.tx_in_flight(), 0u);
  CHECK_EQ(f.e.stats().tx_timeouts, 8u);
  CHECK_EQ(f.e.stats().tx_errors, 0u);
  CHECK((f.b.w.now() - t0).ns >= cdc::transmit_limit.ns);
  CHECK((f.b.w.now() - t0).ns < (cdc::transmit_limit + time::milliseconds(100)).ns);
  CHECK(f.b.fn.bulk_out_naks > 0u);
  CHECK(f.b.fn.from_host.empty());
  CHECK_EQ(f.b.pool.available(), f.b.pool.count()); // every lease back
  CHECK_EQ(f.b.hc.running(), 0u);
  // The slots are free again: once the function takes data, a send goes.
  f.b.fn.nak_bulk_out = false;
  REQUIRE(f.send(60, 2));
  f.settle();
  REQUIRE(f.b.fn.from_host.size() == 1u);
  CHECK_EQ(f.b.fn.from_host[0].size(), 60u);
  CHECK_EQ(f.e.stats().tx_timeouts, 8u);
}

TEST_CASE("usb: ECM refuses a send whose deadline cannot be armed") {
  ecm_fixture f;
  REQUIRE(f.ok);
  io::cancel_source fill_src;
  std::vector<std::unique_ptr<exec::executor::deadline>> fill;
  for (;;) {
    auto dl = std::make_unique<exec::executor::deadline>(f.b.ex, fill_src, time::instant::max());
    if (!dl->active())
      break;
    fill.push_back(std::move(dl));
  }
  fill.pop_back(); // one timer free: a frame of whole packets needs two (it and its ZLP)
  CHECK(!f.send(128, 1));
  CHECK_EQ(f.e.stats().timer_failures, 1u);
  CHECK_EQ(f.e.tx_in_flight(), 0u);
  CHECK_EQ(f.b.pool.available(), f.b.pool.count());
  CHECK(f.send(100, 2)); // one deadline: armed
  fill.clear();
  f.settle();
  REQUIRE(f.b.fn.from_host.size() == 1u);
  CHECK_EQ(f.b.fn.from_host[0].size(), 100u);
  CHECK_EQ(f.b.fn.zero_length_out, 0u);
}

// --- teardown (review P13BU-11) -------------------------------------------------------------

task<void> receive_into(ecm& e, lease l, io::completion<std::size_t>& out) {
  out = co_await e.receive(std::move(l));
}
task<void> detach_later(ecm_fixture& f, io::result<void>& out) {
  co_await f.b.ex.sleep_for(time::milliseconds(5));
  CHECK_EQ(f.e.in_flight(), 4u); // the frame, the next frame and its ZLP, the receive
  out = co_await f.e.detach({});
}
task<void> detach_into(ecm& e, io::result<void>& out) { out = co_await e.detach({}); }
task<void> receive_and_detach(ecm_fixture& f, io::completion<std::size_t>& rx,
                              io::result<void>& out) {
  co_await when_all(receive_into(f.e, f.b.pool.try_acquire(), rx), detach_later(f, out));
}

TEST_CASE("usb: review P13BU-11 detach cancels what is in flight and returns once it completed") {
  ecm_fixture f;
  REQUIRE(f.ok);
  f.b.hc.hang = true; // nothing completes on its own
  REQUIRE(f.send(100, 1));
  REQUIRE(f.send(128, 2));
  io::completion<std::size_t> rx{std::size_t{0}, {}};
  io::result<void> r = std::unexpected(io::error::closed);
  REQUIRE(f.b.run(receive_and_detach(f, rx, r)));
  CHECK(r.has_value());
  CHECK_EQ(f.e.in_flight(), 0u);
  CHECK(!rx.status && rx.status.error() == io::error::not_connected);
  CHECK(!rx.buffer.empty()); // the receive's lease came back with it
  rx.buffer.reset();
  CHECK_EQ(f.b.pool.available(), f.b.pool.count());
  CHECK_EQ(f.e.stats().tx_timeouts, 0u); // torn down, not timed out
  CHECK_EQ(f.e.stats().detaches, 1u);
  CHECK(!f.e.ready());
  CHECK(f.e.link_changed() == std::optional<bool>(false));
  // Detached: sends and receives fail with not_connected (a receive loop backs off and
  // retries), not closed (it would stop).
  lease l = f.b.pool.try_acquire();
  l.append(60);
  CHECK(f.e.try_transmit(std::move(l)).error() == io::error::not_connected);
  f.b.hc.hang = false;
  auto again = f.receive_now();
  CHECK(!again.status && again.status.error() == io::error::not_connected);
  // A second detach has nothing left to wait for.
  REQUIRE(f.b.run(detach_into(f.e, r)));
  CHECK(r.has_value());
  CHECK_EQ(f.e.stats().detaches, 1u);
}

// --- recovery (review P13BU-11) -------------------------------------------------------------

using pool_type = fixed_buffer_pool<2048, 32>;
using root = cdc::root_path<sim_host, exec::executor>;
using hub_path_t = cdc::hub_path<sim_host, exec::executor>;

// A composition's view of the function across losses: the supervisor, the notification
// reader, a receive loop (net::receive_loop's rules: back off after an error, stop on
// closed or canceled) and the link as a watcher every 250 ms sees it (rpi.cpp's
// watch_link).
template <class Path>
struct recovery {
  template <class... A>
  explicit recovery(bench& bb, A&&... a)
      : b(bb), e(bb.hc, bb.ex), path(bb.hc, bb.ex, std::forward<A>(a)...),
        sup(e, path, bb.ex, bb.pool) {}
  bench& b;
  ecm e;
  Path path;
  cdc::ecm_supervisor<ecm, Path, exec::executor, pool_type> sup;
  io::cancel_source stop;
  std::vector<bool> links;
  std::uint64_t rx_frames = 0, rx_not_connected = 0, rx_closed = 0, rx_other = 0;

  bool up() {
    io::result<void> r = std::unexpected(io::error::closed);
    return b.run(first_up(*this, r)) && r.has_value();
  }
  static task<void> first_up(recovery& x, io::result<void>& out) {
    out = co_await x.sup.attempt({});
  }
  bool send(std::size_t n, std::uint8_t k) {
    lease l = b.pool.try_acquire();
    std::memset(l.append(static_cast<std::uint32_t>(n)).data(), k, n);
    return e.try_transmit(std::move(l)).has_value();
  }
};

template <class P>
task<void> rx_loop(recovery<P>& x) {
  const io::cancel_token stop = x.stop.token();
  while (!stop.requested()) {
    auto c = co_await x.e.receive(x.b.pool.try_acquire(), stop);
    if (c.status) {
      ++x.rx_frames;
      continue;
    }
    if (c.status.error() == io::error::canceled)
      break;
    if (c.status.error() == io::error::closed) {
      ++x.rx_closed;
      break;
    }
    ++(c.status.error() == io::error::not_connected ? x.rx_not_connected : x.rx_other);
    co_await x.b.ex.sleep_for(time::milliseconds(20), stop);
  }
}
template <class P>
task<void> link_watch(recovery<P>& x) {
  while (co_await x.b.ex.sleep_for(time::milliseconds(250), x.stop.token()))
    if (auto c = x.e.link_changed())
      x.links.push_back(*c);
}
// Whether the function is up again within `limit` (looked at every 10 ms).
template <class P>
task<bool> until_up(recovery<P>& x, time::duration limit) {
  const time::instant end = x.b.ex.now() + limit;
  while (!x.e.ready() && x.b.ex.now() < end)
    co_await x.b.ex.sleep_for(time::milliseconds(10));
  co_return x.e.ready();
}
// Whether the loss was noticed (the function torn down) within `limit`.
template <class P>
task<bool> until_down(recovery<P>& x, time::duration limit) {
  const time::instant end = x.b.ex.now() + limit;
  while (x.e.ready() && x.b.ex.now() < end)
    co_await x.b.ex.sleep_for(time::milliseconds(1));
  co_return !x.e.ready();
}
template <class P>
task<void> scenario(recovery<P>& x, task<void> script) {
  co_await when_all(x.sup.run(x.stop.token()), x.e.run(x.stop.token()), rx_loop(x), link_watch(x),
                    std::move(script));
}
// After a scenario: nothing in flight, every lease back.
template <class P>
void check_quiet(recovery<P>& x) {
  CHECK_EQ(x.e.in_flight(), 0u);
  CHECK_EQ(x.b.hc.running(), 0u);
  CHECK_EQ(x.b.pool.available(), x.b.pool.count());
  CHECK_EQ(x.rx_closed, 0u);
}

task<void> unplug_mid_transfer(recovery<root>& x) {
  bench& b = x.b;
  b.fn.nak_bulk_out = true;
  CHECK(x.send(100, 1));
  co_await b.ex.sleep_for(time::milliseconds(100));
  CHECK(x.e.in_flight() >= 2u); // the send (NAKed) and the receive (and a notification read)
  b.hc.detach();                // mid-transfer
  // Away longer than an attempt waits for a connect (root_connect_limit): one fails.
  co_await b.ex.sleep_for(time::milliseconds(3000));
  CHECK(!x.e.ready());
  CHECK(!x.send(60, 2)); // not_connected while it is away
  b.fn.nak_bulk_out = false;
  b.hc.attach(&b.fn);
  CHECK(co_await until_up(x, time::seconds(10)));
  b.fn.to_host.push_back(testing_bytes(80, std::byte{0x42}));
  CHECK(x.send(60, 3));
  co_await b.ex.sleep_for(time::milliseconds(500));
  x.stop.request_cancel();
}

TEST_CASE("usb: review P13BU-11 a function unplugged mid-transfer comes back up") {
  bench b;
  recovery<root> x(b);
  REQUIRE(x.up());
  const auto mac = x.e.mac();
  REQUIRE(b.run(scenario(x, unplug_mid_transfer(x)), time::seconds(60), 200'000));
  CHECK_EQ(x.sup.stats().losses, 1u);
  CHECK_EQ(x.sup.stats().recoveries, 1u);
  CHECK(x.sup.stats().failed_attempts >= 1u); // no device for a while: tried again
  CHECK_EQ(x.e.stats().detaches, 1u);
  CHECK(x.e.ready());
  CHECK(x.e.mac() == mac);
  REQUIRE(x.links.size() == 2u);
  CHECK(!x.links[0]);
  CHECK(x.links[1]);
  CHECK(x.rx_not_connected >= 1u); // the receive in flight, then the retries
  CHECK_EQ(x.rx_frames, 1u);
  REQUIRE(b.fn.from_host.size() == 1u); // the frame lost with the device never arrived
  CHECK_EQ(b.fn.from_host[0].size(), 60u);
  CHECK_EQ(b.fn.address, root::address);
  check_quiet(x);
}

// Flaps of every length, from shorter than the supervisor's look (and the link
// watcher's) to longer than an attach attempt.
task<void> flaps(recovery<root>& x, unsigned& recovered) {
  bench& b = x.b;
  const int away_ms[] = {5, 30, 300, 1200, 60, 2600, 10};
  for (int ms : away_ms) {
    co_await b.ex.sleep_for(time::milliseconds(40));
    b.hc.detach();
    co_await b.ex.sleep_for(time::milliseconds(ms));
    b.hc.attach(&b.fn);
    if (co_await until_down(x, time::seconds(1)) && co_await until_up(x, time::seconds(10)))
      ++recovered;
    co_await b.ex.sleep_for(time::milliseconds(300)); // the watcher looks once more
  }
  b.fn.to_host.push_back(testing_bytes(70, std::byte{0x17}));
  CHECK(x.send(64, 1)); // whole packets: its ZLP too
  co_await b.ex.sleep_for(time::milliseconds(300));
  x.stop.request_cancel();
}

TEST_CASE("usb: review P13BU-11 repeated flaps each go down and come back up") {
  bench b;
  recovery<root> x(b);
  REQUIRE(x.up());
  unsigned recovered = 0;
  REQUIRE(b.run(scenario(x, flaps(x, recovered)), time::seconds(120), 400'000));
  CHECK_EQ(recovered, 7u);
  CHECK_EQ(x.sup.stats().losses, 7u);
  CHECK_EQ(x.sup.stats().recoveries, 7u);
  CHECK_EQ(x.e.stats().detaches, 7u);
  // Every outage reached the watcher as a down and an up, the short ones too.
  REQUIRE(x.links.size() == 14u);
  for (std::size_t i = 0; i < x.links.size(); ++i)
    CHECK(x.links[i] == (i % 2 == 1));
  CHECK_EQ(x.rx_frames, 1u);
  REQUIRE(b.fn.from_host.size() == 1u);
  CHECK_EQ(b.fn.from_host[0].size(), 64u);
  check_quiet(x);
}

// Another function in its place (another MAC address), then a device with no ECM
// function at all, then the original again.
task<void> comes_back_different(recovery<root>& x, ecm_model& other,
                                usb::testing::hub_model& not_ecm) {
  bench& b = x.b;
  co_await b.ex.sleep_for(time::milliseconds(100));
  b.hc.detach();
  b.hc.attach(&other);
  co_await b.ex.sleep_for(time::seconds(3));
  CHECK(!x.e.ready());
  CHECK(x.e.stats().refused >= 1u);
  CHECK(x.sup.last_error() == io::error::address_unavailable);
  CHECK(!x.send(60, 1));
  b.hc.detach();
  b.hc.attach(&not_ecm);
  co_await b.ex.sleep_for(time::seconds(3));
  CHECK(!x.e.ready());
  CHECK(x.sup.last_error() == io::error::unsupported);
  b.hc.detach();
  b.hc.attach(&b.fn);
  CHECK(co_await until_up(x, time::seconds(10)));
  CHECK(x.send(60, 2));
  co_await b.ex.sleep_for(time::milliseconds(300));
  x.stop.request_cancel();
}

TEST_CASE("usb: review P13BU-11 a function that comes back different is not taken") {
  bench b;
  recovery<root> x(b);
  REQUIRE(x.up());
  const auto mac = x.e.mac();
  ecm_model::options o;
  o.mac = io::mac_address{{0x02, 0x00, 0x00, 0x00, 0x00, 0x99}};
  ecm_model other(o);
  usb::testing::hub_model not_ecm;
  REQUIRE(b.run(scenario(x, comes_back_different(x, other, not_ecm)), time::seconds(60), 200'000));
  CHECK(x.e.mac() == mac);
  CHECK_EQ(x.sup.stats().losses, 1u);
  CHECK_EQ(x.sup.stats().recoveries, 1u);
  CHECK(x.sup.stats().failed_attempts >= 4u);
  CHECK_EQ(other.data_on(), false); // never brought to its data interface
  REQUIRE(x.links.size() == 2u);
  CHECK(!x.links[0]);
  CHECK(x.links[1]);
  REQUIRE(b.fn.from_host.size() == 1u);
  check_quiet(x);
}

// The function reset itself (it answers at address 0 again) with the port still up: only
// its transfers failing (gone()) show the loss.
task<void> loses_its_address(recovery<root>& x) {
  bench& b = x.b;
  co_await b.ex.sleep_for(time::milliseconds(100));
  b.fn.bus_reset();
  CHECK(co_await until_down(x, time::seconds(1)));
  CHECK(co_await until_up(x, time::seconds(10)));
  CHECK(x.send(60, 1));
  co_await b.ex.sleep_for(time::milliseconds(300));
  x.stop.request_cancel();
}

TEST_CASE("usb: review P13BU-11 a function that lost its address is found gone and brought back") {
  bench b;
  recovery<root> x(b);
  REQUIRE(x.up());
  REQUIRE(b.run(scenario(x, loses_its_address(x)), time::seconds(30), 200'000));
  CHECK_EQ(x.sup.stats().losses, 1u);
  CHECK_EQ(x.sup.stats().recoveries, 1u);
  CHECK_EQ(b.fn.address, root::address);
  REQUIRE(b.fn.from_host.size() == 1u);
  check_quiet(x);
}

// Nothing in flight (no receive, no notification read): only the path's look at the port
// shows the loss, on the root port and behind a hub.
template <class P>
task<void> bare(recovery<P>& x, task<void> script) {
  co_await when_all(x.sup.run(x.stop.token()), std::move(script));
}
task<void> quiet_root_flap(recovery<root>& x, bool& down, bool& up) {
  co_await x.b.ex.sleep_for(time::milliseconds(100));
  x.b.hc.detach();
  co_await x.b.ex.sleep_for(time::milliseconds(5));
  x.b.hc.attach(&x.b.fn); // connected again, but not enabled until a reset
  down = co_await until_down(x, time::seconds(1));
  up = co_await until_up(x, time::seconds(10));
  x.stop.request_cancel();
}
task<void> quiet_hub_flap(recovery<hub_path_t>& x, usb::testing::hub_model& hm, bool& down,
                          bool& up) {
  co_await x.b.ex.sleep_for(time::milliseconds(100));
  hm.unplug(2);
  co_await x.b.ex.sleep_for(time::milliseconds(5));
  hm.plug(2, &x.b.fn);
  down = co_await until_down(x, time::seconds(1));
  up = co_await until_up(x, time::seconds(10));
  x.stop.request_cancel();
}

TEST_CASE("usb: review P13BU-11 a loss with nothing in flight is noticed at the port") {
  {
    bench b;
    recovery<root> x(b);
    REQUIRE(x.up());
    bool down = false, up = false;
    REQUIRE(b.run(bare(x, quiet_root_flap(x, down, up)), time::seconds(30), 100'000));
    CHECK(down);
    CHECK(up);
    CHECK_EQ(x.sup.stats().recoveries, 1u);
  }
  {
    bench b;
    usb::testing::hub_model hm;
    b.hc.attach(&hm);
    hm.plug(2, &b.fn);
    recovery<hub_path_t> x(b, b.pool.try_acquire());
    REQUIRE(x.up());
    bool down = false, up = false;
    REQUIRE(b.run(bare(x, quiet_hub_flap(x, hm, down, up)), time::seconds(30), 100'000));
    CHECK(down);
    CHECK(up);
    CHECK_EQ(x.sup.stats().recoveries, 1u);
    CHECK_EQ(x.path.port(), 2);
  }
}

// Behind a hub: the function unplugged from its hub port mid-transfer and plugged into
// another, then the hub itself lost from the root port and plugged in again.
task<void> hub_losses(recovery<hub_path_t>& x, usb::testing::hub_model& hm) {
  bench& b = x.b;
  b.fn.nak_bulk_out = true;
  CHECK(x.send(100, 1));
  co_await b.ex.sleep_for(time::milliseconds(100));
  hm.unplug(2); // mid-transfer
  co_await b.ex.sleep_for(time::milliseconds(1500));
  CHECK(!x.e.ready());
  b.fn.nak_bulk_out = false;
  hm.plug(3, &b.fn);
  CHECK(co_await until_up(x, time::seconds(10)));
  CHECK_EQ(x.path.port(), 3);
  co_await b.ex.sleep_for(time::milliseconds(300));
  b.hc.detach(); // the hub goes, the function with it
  co_await b.ex.sleep_for(time::milliseconds(700));
  b.hc.attach(&hm);
  CHECK(co_await until_up(x, time::seconds(10)));
  // A flap of the function's hub port shorter than the supervisor's look.
  hm.unplug(3);
  co_await b.ex.sleep_for(time::milliseconds(20));
  hm.plug(3, &b.fn);
  CHECK(co_await until_down(x, time::seconds(1)));
  CHECK(co_await until_up(x, time::seconds(10)));
  b.fn.to_host.push_back(testing_bytes(90, std::byte{0x21}));
  CHECK(x.send(60, 2));
  co_await b.ex.sleep_for(time::milliseconds(300));
  x.stop.request_cancel();
}

TEST_CASE("usb: review P13BU-11 a function behind a hub comes back after port and hub losses") {
  bench b;
  usb::testing::hub_model hm;
  b.hc.attach(&hm);
  hm.plug(2, &b.fn);
  recovery<hub_path_t> x(b, b.pool.try_acquire());
  REQUIRE(x.up());
  CHECK_EQ(x.path.port(), 2);
  CHECK_EQ(b.fn.address, 3); // 1 + its port
  REQUIRE(b.run(scenario(x, hub_losses(x, hm)), time::seconds(60), 400'000));
  CHECK_EQ(x.sup.stats().losses, 3u);
  CHECK_EQ(x.sup.stats().recoveries, 3u);
  REQUIRE(x.links.size() == 6u);
  for (std::size_t i = 0; i < x.links.size(); ++i)
    CHECK(x.links[i] == (i % 2 == 1));
  CHECK_EQ(x.rx_frames, 1u);
  REQUIRE(b.fn.from_host.size() == 1u);
  CHECK_EQ(b.fn.from_host[0].size(), 60u);
  CHECK_EQ(b.fn.address, 4); // 1 + its new port
  // The hub's own lease is with the hub: the rest are back.
  CHECK_EQ(x.e.in_flight(), 0u);
  CHECK_EQ(b.pool.available(), b.pool.count() - 1);
  CHECK_EQ(x.rx_closed, 0u);
}

// --- a full timer heap (finding P13B-C1) ----------------------------------------------------

// Keeps the timer heap full for `hold` (the bench's filler takes every slot a timer frees
// before a task runs, so each loop's next wait is refused), then lets the device run on for
// a second with the heap free again and stops.
task<void> full_heap(recovery<root>& x, time::duration hold, std::uint64_t& started_full) {
  bench& b = x.b;
  co_await b.ex.sleep_for(time::milliseconds(300)); // the loops in their waits
  exec::testing::heap_filler fill(b.ex, b.ex.now() + hold);
  fill.pass();
  b.filler = &fill;
  const auto started0 = b.hc.started;
  while (fill.filling()) // until the filler's own timers fire and leave the heap free
    (void)co_await b.ex.wait_timer_room();
  started_full = b.hc.started - started0;
  b.filler = nullptr;
  co_await b.ex.sleep_for(time::seconds(1));
  x.stop.request_cancel();
}
task<void> heap_scenario(recovery<root>& x, task<void> script) {
  co_await when_all(x.sup.run(x.stop.token()), x.e.run(x.stop.token()), std::move(script));
}

TEST_CASE("usb: P13B-C1 with the timer heap full the ECM reader and the supervisor wait for a "
          "timer, not in a spin") {
  // Both waited through io::pause_until, which yields once when no timer can be armed:
  // each then went round at once (a notification read, a check), so the core spun and
  // the host started transfers back to back for as long as the heap stayed full.
  bench b;
  recovery<root> x(b);
  REQUIRE(x.up());
  std::uint64_t started_full = 0;
  const auto checks0 = b.hc.started;
  // A spin is a pass of the loop without time moving on: 20,000 passes are far more than
  // the 4 s of waits take.
  REQUIRE(b.run(heap_scenario(x, full_heap(x, time::seconds(3), started_full)), time::seconds(10),
                20'000));
  CHECK(started_full <= 1u); // at most the notification read the fill found waiting
  CHECK(x.e.stats().timer_failures >= 1u);
  CHECK(x.sup.stats().timer_failures >= 1u);
  // After the heap freed, the reader and the supervisor run again on their periods: a
  // notification read every 100 ms in the last second.
  CHECK(b.hc.started - checks0 >= started_full + 9);
  CHECK(x.e.ready());
  CHECK_EQ(x.sup.stats().losses, 0u);
  CHECK_EQ(x.e.in_flight(), 0u);
}

// hub_path::present() with every slot of the heap taken: the port-status request cannot be
// timed, which says nothing of the port.
task<void> present_with_heap_full(recovery<hub_path_t>& x, std::uint64_t& requests, bool& present) {
  bench& b = x.b;
  exec::testing::heap_filler fill(b.ex, b.ex.now() + time::seconds(1));
  fill.pass();
  const auto failures0 = b.ex.stats().timer_arm_failures;
  present = co_await x.path.present({});
  requests = b.ex.stats().timer_arm_failures - failures0;
}
task<void> present_now(recovery<hub_path_t>& x, bool& present) {
  present = co_await x.path.present({});
}

TEST_CASE("usb: P13B-C1 behind a hub, a port status that could not be timed is not a loss") {
  // The 3B's supervisor took it as a loss: with the timer heap full it tore down a working
  // function, and the link went down and up (the Pi twin's fault matrix).
  bench b;
  usb::testing::hub_model hm;
  b.hc.attach(&hm);
  hm.plug(2, &b.fn);
  recovery<hub_path_t> x(b, b.pool.try_acquire());
  REQUIRE(x.up());
  std::uint64_t refused = 0;
  bool present = false;
  REQUIRE(b.run(present_with_heap_full(x, refused, present)));
  CHECK(refused >= 1u); // the request's deadline was refused
  CHECK(present);
  // The port's real state still counts once a timer can be armed.
  hm.unplug(2);
  REQUIRE(b.run(present_now(x, present)));
  CHECK(!present);
}

} // namespace
