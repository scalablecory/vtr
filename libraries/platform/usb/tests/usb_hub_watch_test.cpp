// Part of usb_test: hot-plug on every port of a hub (hub_watch.hpp) against the simulated
// host and hub: what the status-change endpoint reports and what it may do wrong, devices
// that come, go and are exchanged, over-current, an empty pool and a lost hub.
#include "sim_bench.hpp"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/usb/hub.hpp>
#include <vtr/usb/hub_watch.hpp>

using namespace usb_tests;

namespace {

using usb::testing::hub_model;
using usb::testing::put;
using usb::testing::reply;
using hub = hub_device<sim_host, exec::executor, buffer_pool>;

// Enumerates what connects at address 1 + its port, and writes down what it was told.
struct recorder {
  recorder(hub& on, bench& with) : driver(&on), bus(&with) {}
  hub* driver;
  bench* bus;
  std::array<device, hub_max_ports + 1> devices{};
  std::string log; // "+2" a device on port 2, "-2" it went, "!2" its enumeration failed
  bool take = true;

  task<bool> connected(std::uint8_t port, io::cancel_token stop) {
    log += "+" + std::to_string(port);
    if (!take) { // looked at, and left at address 0
      (void)co_await driver->reset_port(port, stop);
      co_return false;
    }
    lease scratch = bus->pool.try_acquire();
    const auto r = co_await driver->enumerate_port(port, static_cast<std::uint8_t>(1 + port),
                                                   scratch, devices[port], stop);
    if (!r)
      log += "!" + std::to_string(port);
    co_return r.has_value();
  }
  task<void> disconnected(std::uint8_t port) {
    log += "-" + std::to_string(port);
    if (put_back != nullptr)
      model->plug(port, std::exchange(put_back, nullptr));
    co_return;
  }
  // Plugged in again while the sink lets go of what was there.
  hub_model* model = nullptr;
  usb::testing::function* put_back = nullptr;
};
static_assert(hub_sink<recorder>);

using watcher = hub_watcher<hub, recorder>;

// A started hub on the root port (address 1) with its watcher, not yet running.
struct watch_bench {
  explicit watch_bench(std::uint8_t ports = 4)
      : hm(ports), driver(bus.hc, bus.ex, bus.pool), sink(driver, bus), watch(driver, sink) {
    bus.hc.attach(&hm);
    io::result<void> r = std::unexpected(io::error::closed);
    up = bus.run(start(*this, r)) && r.has_value();
  }
  static task<void> start(watch_bench& x, io::result<void>& out) {
    co_await do_enumerate(x.bus, 1, x.hd, out);
    if (out)
      out = co_await x.driver.start(x.hd, {});
  }
  static task<void> watching(watch_bench& x) { x.end = co_await x.watch.run(x.stop.token()); }

  // Runs the watcher beside `script`, which begins at once; stops it when the script ends.
  // False if it does not end, or spins.
  bool run(task<void> script) {
    return bus.run(both(*this, std::move(script)), time::seconds(120), 200'000);
  }
  static task<void> both(watch_bench& x, task<void> script) {
    co_await when_all(watching(x), then_stop(x, std::move(script)));
  }
  static task<void> then_stop(watch_bench& x, task<void> script) {
    co_await std::move(script);
    x.stop.request_cancel();
  }
  auto sleep(int ms) { return bus.ex.sleep_for(time::milliseconds(ms)); }

  bench bus;
  hub_model hm;
  hub driver;
  recorder sink;
  watcher watch;
  device hd;
  io::cancel_source stop;
  io::error end{};
  bool up = false;
};

testing_bytes report(std::initializer_list<unsigned> v) {
  testing_bytes out;
  put(out, v);
  return out;
}

TEST_CASE("usb: a hub's change report parses, and one that says nothing is refused") {
  CHECK_EQ(parse_hub_changes(report({0x06}), 4).value_or(0xffff), 0x06u);
  CHECK_EQ(parse_hub_changes(report({0x01}), 4).value_or(0xffff), 0x01u);
  CHECK_EQ(parse_hub_changes(report({0x80}), 7).value_or(0xffff), 0x80u);
  CHECK_EQ(parse_hub_changes(report({0x00, 0x01}), 8).value_or(0xffff), 0x100u);
  CHECK_EQ(parse_hub_changes(report({0x00, 0x80}), 15).value_or(0xffff), 0x8000u);
  CHECK_EQ(parse_hub_changes(report({0x02, 0xff}), 4).value_or(0xffff), 0x02u); // longer
  CHECK_EQ(parse_hub_changes(report({0x24}), 4).value_or(0xffff), 0x04u);       // and a port 5
  CHECK_EQ(parse_hub_changes(report({0x00}), 4).value_or(0xffff), 0u);
  CHECK(!parse_hub_changes(report({}), 4));
  CHECK(!parse_hub_changes(report({0x02}), 8)); // short of port 8's bit
  CHECK(!parse_hub_changes(report({0xe0}), 4)); // no port it has
}

TEST_CASE("usb: a hub's status-change endpoint is found, and only a hub's") {
  const auto with = [](std::uint8_t cls, std::uint8_t alternate, std::uint8_t address,
                       std::uint8_t type, std::uint8_t mps) {
    return report({9, 2,   25, 0, 1, 1, 0, 0xe0,    0,    9,   4, 0, alternate,
                   1, cls, 0,  0, 0, 7, 5, address, type, mps, 0, 12});
  };
  const auto good = with(class_hub, 0, 0x81, 3, 1);
  const auto e = find_change_endpoint(good);
  REQUIRE(e.has_value());
  CHECK_EQ(e->number(), 1u);
  CHECK_EQ(e->interval, 12u);
  CHECK(!find_change_endpoint(with(3, 0, 0x81, 3, 1)));          // another class
  CHECK(!find_change_endpoint(with(class_hub, 1, 0x81, 3, 1)));  // the second setting
  CHECK(!find_change_endpoint(with(class_hub, 0, 0x01, 3, 1)));  // OUT
  CHECK(!find_change_endpoint(with(class_hub, 0, 0x81, 2, 1)));  // bulk
  CHECK(!find_change_endpoint(with(class_hub, 0, 0x81, 3, 65))); // over the packet limit
}

TEST_CASE("usb: an interrupt endpoint's period follows its speed") {
  CHECK(interrupt_period(speed::full, 255) == time::milliseconds(255));
  CHECK(interrupt_period(speed::low, 0) == time::milliseconds(1));
  CHECK(interrupt_period(speed::high, 1) == time::microseconds(125));
  CHECK(interrupt_period(speed::high, 12) == time::milliseconds(256));
  CHECK(interrupt_period(speed::high, 255) == time::milliseconds(256));
}

// --- what comes and goes ------------------------------------------------------------------------

task<void> come_and_go(watch_bench& x, ecm_model& other) {
  co_await x.sleep(1500); // the device that was there
  CHECK(x.sink.log == "+2");
  CHECK_EQ(x.bus.fn.address, 3);
  CHECK(!x.watch.polling());
  const auto looks = x.hm.status_reads;
  co_await x.sleep(5000);
  CHECK_EQ(x.hm.status_reads, looks); // nothing changed: no port is read
  x.hm.plug(4, &other);
  co_await x.sleep(1000);
  CHECK(x.sink.log == "+2+4");
  CHECK_EQ(other.address, 5);
  CHECK_EQ(x.watch.taken(), (1u << 2) | (1u << 4));
  CHECK_EQ(x.bus.fn.address, 3); // the other device was left alone
  x.hm.unplug(2);
  co_await x.sleep(1000);
  CHECK(x.sink.log == "+2+4-2");
  CHECK(x.hm.port_[4].enabled);
  x.hm.plug(2, &x.bus.fn);
  co_await x.sleep(1000);
  CHECK(x.sink.log == "+2+4-2+2");
}

TEST_CASE("usb: devices plugged into any port of a hub come and go, each told once") {
  watch_bench x;
  REQUIRE(x.up);
  x.hm.plug(2, &x.bus.fn);
  ecm_model other;
  REQUIRE(x.run(come_and_go(x, other)));
  CHECK(x.end == io::error::canceled);
  CHECK(x.sink.log == "+2+4-2+2"); // stopped: nothing is said of the devices still there
  CHECK_EQ(x.watch.stats().connects, 3u);
  CHECK_EQ(x.watch.stats().disconnects, 1u);
  CHECK_EQ(x.watch.stats().bad_reports, 0u);
  for (const auto& p : x.hm.port_)
    CHECK(!p.changed());
  CHECK_EQ(x.bus.pool.available(), x.bus.pool.count());
}

task<void> exchange(watch_bench& x, ecm_model& other) {
  co_await x.sleep(1000);
  CHECK(x.sink.log == "+2");
  x.hm.unplug(2); // and another in its place before the hub is read
  x.hm.plug(2, &other);
  co_await x.sleep(1000);
  CHECK(x.sink.log == "+2-2+2");
  CHECK_EQ(other.address, 3);
  CHECK_EQ(x.hm.disables, 1u); // what tells a controller that its device is gone
}

TEST_CASE("usb: a device exchanged between two reports is a loss and a connection") {
  watch_bench x;
  REQUIRE(x.up);
  x.hm.plug(2, &x.bus.fn);
  ecm_model other;
  REQUIRE(x.run(exchange(x, other)));
}

task<void> put_back(watch_bench& x) {
  x.sink.model = &x.hm;
  std::string wanted = "+2";
  co_await x.sleep(1000);
  for (int round = 0; round < 5; ++round) {
    x.sink.put_back = &x.bus.fn;
    x.hm.unplug(2);
    co_await x.sleep(2000);
    wanted += "-2+2";
    CHECK_EQ(x.sink.log, wanted);
  }
}

TEST_CASE("usb: a device put back while its loss is being told is met again") {
  watch_bench x;
  REQUIRE(x.up);
  x.hm.plug(2, &x.bus.fn);
  REQUIRE(x.run(put_back(x)));
}

task<void> bounce(watch_bench& x) {
  co_await x.sleep(600);
  x.hm.plug(3, &x.bus.fn);
  for (int i = 0; i < 20; ++i) { // the plug's contacts
    co_await x.sleep(40);
    x.hm.unplug(3);
    x.hm.plug(3, &x.bus.fn);
  }
  CHECK(x.sink.log.empty());
  co_await x.sleep(1000);
}

TEST_CASE("usb: a connection that bounces is given to the sink once it is still") {
  watch_bench x;
  REQUIRE(x.up);
  REQUIRE(x.run(bounce(x)));
  CHECK(x.sink.log == "+3");
  CHECK_EQ(x.hm.resets, 1u);
}

task<void> disabled_by_hub(watch_bench& x) {
  co_await x.sleep(1000);
  x.hm.port_error(2);
  co_await x.sleep(1000);
}

TEST_CASE("usb: a port the hub disabled after an error is a loss, and its device comes back") {
  watch_bench x;
  REQUIRE(x.up);
  x.hm.plug(2, &x.bus.fn);
  REQUIRE(x.run(disabled_by_hub(x)));
  CHECK(x.sink.log == "+2-2+2");
  CHECK(x.hm.port_[2].enabled);
  CHECK(!x.hm.port_[2].changed()); // C_PORT_ENABLE too
}

task<void> not_taken(watch_bench& x) {
  co_await x.sleep(1000);
  CHECK(x.sink.log == "+2");
  x.hm.error_changes = true; // looks at every port from now on
  co_await x.sleep(3000);
  CHECK(x.watch.polling());
  CHECK(x.sink.log == "+2");     // not offered again
  CHECK(!x.hm.port_[2].enabled); // though the sink left it reset
  x.hm.unplug(2);
  co_await x.sleep(1000);
  CHECK(x.sink.log == "+2"); // nothing it had is gone
  x.sink.take = true;
  x.hm.plug(2, &x.bus.fn);
  co_await x.sleep(1000);
}

task<void> refused_exchanged(watch_bench& x) {
  co_await x.sleep(1000);
  CHECK(x.sink.log == "+2");
  x.sink.take = true;
  x.hm.unplug(2);
  x.hm.plug(2, &x.bus.fn);
  co_await x.sleep(1000);
}

TEST_CASE("usb: the device that replaces a refused one is offered to the sink") {
  watch_bench x;
  REQUIRE(x.up);
  x.sink.take = false;
  ecm_model refused;
  x.hm.plug(2, &refused);
  REQUIRE(x.run(refused_exchanged(x)));
  CHECK(x.sink.log == "+2+2");
  CHECK_EQ(x.bus.fn.address, 3);
}

task<void> wait_a_second(watch_bench& x) { co_await x.sleep(1000); }

TEST_CASE("usb: a device whose connection was acknowledged before the watch is found") {
  watch_bench x;
  REQUIRE(x.up);
  x.hm.plug(2, &x.bus.fn);
  x.hm.port_[2].c_connection = false; // nothing for the hub to report
  REQUIRE(x.run(wait_a_second(x)));
  CHECK(x.sink.log == "+2");
}

TEST_CASE("usb: a device the sink does not take is left until it is plugged again") {
  watch_bench x;
  REQUIRE(x.up);
  x.sink.take = false;
  x.hm.plug(2, &x.bus.fn);
  REQUIRE(x.run(not_taken(x)));
  CHECK(x.sink.log == "+2+2");
  CHECK_EQ(x.watch.stats().refused, 1u);
  CHECK_EQ(x.watch.stats().disconnects, 1u);
  CHECK_EQ(x.watch.taken(), 1u << 2);
}

task<void> half_enumerated(watch_bench& x) {
  co_await x.sleep(1000);
  CHECK(x.sink.log == "+1!1+2");
}

TEST_CASE("usb: a device that fails enumeration is left behind a disabled port") {
  watch_bench x;
  REQUIRE(x.up);
  ecm_model bad;
  bad.stall_descriptor_type = descriptor::device;
  x.hm.plug(1, &bad);
  x.hm.plug(2, &x.bus.fn);
  REQUIRE(x.run(half_enumerated(x)));
  CHECK(!x.hm.port_[1].enabled);
  CHECK_EQ(x.bus.fn.address, 3);
}

// --- what the endpoint may do -------------------------------------------------------------------

task<void> halted_once(watch_bench& x) {
  co_await x.sleep(600);
  x.hm.plug(1, &x.bus.fn); // a report, so that the endpoint's toggle has moved
  co_await x.sleep(1000);
  x.hm.halted_changes = true;
  co_await x.sleep(1000);
  x.hm.unplug(1);
  co_await x.sleep(600);
}

TEST_CASE("usb: a halted status-change endpoint is cleared and read on") {
  watch_bench x;
  REQUIRE(x.up);
  REQUIRE(x.run(halted_once(x)));
  CHECK(x.sink.log == "+1-1");
  CHECK_EQ(x.hm.halts_cleared, 1u);
  CHECK_EQ(x.watch.stats().halts, 1u);
  CHECK_EQ(x.watch.stats().read_errors, 1u);
  CHECK_EQ(x.bus.hc.toggle_mismatches, 0u);
  CHECK(!x.watch.polling());
}

task<void> failing_endpoint(watch_bench& x) {
  co_await x.sleep(2000);
  CHECK(x.watch.polling());
  const auto looks = x.hm.status_reads;
  co_await x.sleep(2500);
  // Four ports every 250 ms, not in a spin.
  CHECK(x.hm.status_reads - looks >= 32u);
  CHECK(x.hm.status_reads - looks <= 44u);
  x.hm.plug(3, &x.bus.fn);
  co_await x.sleep(800);
  CHECK(x.sink.log == "+3");
  x.hm.unplug(3);
  co_await x.sleep(800);
}

TEST_CASE("usb: a hub whose status-change endpoint always fails has its ports polled") {
  for (bool stalls : {true, false}) {
    watch_bench x;
    REQUIRE(x.up);
    (stalls ? x.hm.stall_changes : x.hm.error_changes) = true;
    REQUIRE(x.run(failing_endpoint(x)));
    CHECK(x.sink.log == "+3-3");
    CHECK_EQ(x.watch.stats().read_errors, static_cast<std::uint64_t>(hub_read_tries));
    CHECK_EQ(x.watch.stats().halts, stalls ? static_cast<std::uint64_t>(hub_read_tries) : 0u);
  }
}

// Lets `count` status-change reads fail.
task<void> read_errors(watch_bench& x, std::uint64_t count) {
  x.hm.error_changes = true;
  const auto end = x.watch.stats().read_errors + count;
  for (int i = 0; i < 1000 && x.watch.stats().read_errors < end; ++i)
    co_await x.sleep(10);
  x.hm.error_changes = false;
}

task<void> two_errors(watch_bench& x) {
  for (int i = 0; i < 4; ++i) { // two failures, then a read the hub does not answer
    co_await x.sleep(600);
    co_await read_errors(x, 2);
  }
}

task<void> errors_around_report(watch_bench& x) {
  co_await x.sleep(600);
  co_await read_errors(x, 2);
  x.hm.plug(1, &x.bus.fn);
  for (int i = 0; i < 100 && x.watch.stats().reports == 0; ++i)
    co_await x.sleep(10);
  co_await read_errors(x, 2); // the reads right after the report
  co_await x.sleep(1000);
}

TEST_CASE("usb: a change report between failed reads ends their run") {
  watch_bench x;
  REQUIRE(x.up);
  REQUIRE(x.run(errors_around_report(x)));
  CHECK_EQ(x.watch.stats().read_errors, 4u);
  CHECK(!x.watch.polling());
  CHECK(x.sink.log == "+1");
}

TEST_CASE("usb: failed reads that are not in a row do not end the use of the endpoint") {
  watch_bench x;
  REQUIRE(x.up);
  REQUIRE(x.run(two_errors(x)));
  CHECK_EQ(x.watch.stats().read_errors, 8u);
  CHECK(!x.watch.polling());
}

task<void> no_endpoint(watch_bench& x) {
  co_await x.sleep(600);
  CHECK(x.watch.polling());
  x.hm.plug(1, &x.bus.fn);
  co_await x.sleep(800);
}

TEST_CASE("usb: a hub without a status-change endpoint has its ports polled") {
  watch_bench x;
  REQUIRE(x.up);
  x.hm.configurations[0][18 + 2] = std::byte{0x01}; // its one endpoint is an OUT
  REQUIRE(x.run(no_endpoint(x)));
  CHECK(x.sink.log == "+1");
  CHECK_EQ(x.watch.stats().read_errors, 0u);
}

task<void> nonsense(watch_bench& x) {
  co_await x.sleep(600);
  x.hm.plug(4, &x.bus.fn);
  co_await x.sleep(3000);
}

TEST_CASE("usb: a change report that makes no sense is answered with a look at every port") {
  for (const auto& r : {report({}), report({0xe0})}) {
    watch_bench x;
    REQUIRE(x.up);
    x.hm.forced_report = r;
    REQUIRE(x.run(nonsense(x)));
    CHECK(x.sink.log == "+4");
    // One report an interval (255 ms), however ready the hub is.
    CHECK(x.watch.stats().reports <= 16u);
    CHECK_EQ(x.watch.stats().bad_reports, x.watch.stats().reports);
    CHECK(x.watch.stats().bad_reports >= 8u);
  }
}

TEST_CASE("usb: a report that fills its packet ends the read") {
  watch_bench x;
  REQUIRE(x.up);
  x.hm.configurations[0][18 + 4] = std::byte{1}; // wMaxPacketSize 1, a 4-port hub's
  REQUIRE(x.run(nonsense(x)));
  CHECK(x.sink.log == "+4");
  CHECK(x.hm.reports >= 1u);
  CHECK_EQ(x.watch.stats().reports, x.hm.reports); // each a read of its own
}

// --- power --------------------------------------------------------------------------------------

task<void> over_current(watch_bench& x) {
  co_await x.sleep(1000);
  x.hm.set_over_current(2, true);
  co_await x.sleep(1000);
  CHECK(x.sink.log == "+2-2"); // without power there is no connection
  CHECK(!x.hm.port_[2].powered);
  x.hm.set_over_current(2, false);
  co_await x.sleep(1000);
  CHECK(x.hm.port_[2].powered);
}

TEST_CASE("usb: a port that lost its power to an over-current gets it back when that ends") {
  watch_bench x;
  REQUIRE(x.up);
  x.hm.plug(2, &x.bus.fn);
  REQUIRE(x.run(over_current(x)));
  CHECK(x.sink.log == "+2-2+2");
  CHECK_EQ(x.watch.stats().over_currents, 2u);
}

task<void> hub_trouble(watch_bench& x) {
  co_await x.sleep(1000);
  x.hm.hub_status = 1; // its own supply is gone
  x.hm.hub_change = 1;
  co_await x.sleep(600);
  CHECK_EQ(x.hm.hub_change, 0u);
  CHECK_EQ(x.watch.stats().over_currents, 0u);
  x.hm.hub_status = 2; // over-current: every port loses its power
  x.hm.hub_change = 2;
  for (auto& p : x.hm.port_)
    p.powered = false;
  co_await x.sleep(600);
  CHECK_EQ(x.hm.hub_change, 0u);
  CHECK(!x.hm.port_[1].powered);
  x.hm.hub_status = 0;
  x.hm.hub_change = 2;
  co_await x.sleep(600);
}

TEST_CASE("usb: the hub's own changes are cleared, and its ports powered after an over-current") {
  watch_bench x;
  REQUIRE(x.up);
  REQUIRE(x.run(hub_trouble(x)));
  CHECK_EQ(x.watch.stats().hub_changes, 3u);
  CHECK_EQ(x.watch.stats().over_currents, 2u);
  for (std::uint8_t p = 1; p <= 4; ++p)
    CHECK(x.hm.port_[p].powered);
}

// --- failures and exhaustion --------------------------------------------------------------------

task<void> port_fails(watch_bench& x) {
  x.hm.port_[2].failing_reads = 2;
  co_await x.sleep(1500);
  CHECK(x.sink.log == "+2");
  CHECK_EQ(x.watch.stats().port_errors, 2u);
  x.hm.port_[3].failing_reads = 1000;
  x.hm.unplug(3);
  const auto before = x.watch.stats().port_errors;
  co_await x.sleep(200);
  x.hm.unplug(2); // seen beside a port that fails
  co_await x.sleep(3000);
  CHECK(x.sink.log == "+2-2");
  CHECK(x.watch.stats().port_errors - before <= 14u); // paced
  x.hm.port_[3].failing_reads = 0;
  x.hm.plug(3, &x.bus.fn);
  co_await x.sleep(1500);
}

TEST_CASE("usb: a port whose requests fail is tried again, and does not hide the others") {
  watch_bench x;
  REQUIRE(x.up);
  x.hm.plug(2, &x.bus.fn);
  REQUIRE(x.run(port_fails(x)));
  CHECK(x.sink.log == "+2-2+3");
  CHECK(!x.watch.polling());
}

task<void> hub_is_silent(watch_bench& x) {
  co_await x.sleep(7000); // longer than request_limit
  x.bus.hc.hang = false;
  co_await x.sleep(1500);
  CHECK(x.sink.log == "+2");
  x.hm.unplug(2);
  co_await x.sleep(1000);
}

TEST_CASE("usb: a hub that takes longer than a request's limit is still watched") {
  watch_bench x;
  REQUIRE(x.up);
  x.hm.plug(2, &x.bus.fn);
  x.bus.hc.hang = true;
  REQUIRE(x.run(hub_is_silent(x)));
  CHECK(x.sink.log == "+2-2");
  CHECK(x.watch.stats().port_errors >= 1u);
}

task<void> starved(watch_bench& x, std::vector<lease>& held) {
  co_await x.sleep(3000);
  CHECK(x.sink.log.empty());
  CHECK(x.driver.no_buffer() >= 8u);
  CHECK(x.driver.no_buffer() <= 64u); // a wait between the tries
  held.clear();
  co_await x.sleep(1500);
  CHECK(x.sink.log == "+2");
  CHECK(!x.watch.polling());
  while (x.bus.pool.available() > 0) // and once the endpoint is known
    held.push_back(x.bus.pool.try_acquire());
  x.hm.unplug(2);
  co_await x.sleep(2000);
  CHECK(x.sink.log == "+2");
  held.clear();
  co_await x.sleep(1000);
}

TEST_CASE("usb: with the hub's pool empty the watcher waits, and loses nothing") {
  watch_bench x;
  REQUIRE(x.up);
  x.hm.plug(2, &x.bus.fn);
  std::vector<lease> held;
  while (x.bus.pool.available() > 0)
    held.push_back(x.bus.pool.try_acquire());
  REQUIRE(x.run(starved(x, held)));
  CHECK(x.sink.log == "+2-2");
  CHECK_EQ(x.watch.stats().port_errors, 0u);
  CHECK(!x.watch.polling());
}

task<void> starved_reset(watch_bench& x, io::result<speed>& out) {
  auto reset = [](watch_bench& on, io::result<speed>& o) -> task<void> {
    o = co_await on.driver.reset_port(2, {});
  };
  auto hold = [](watch_bench& on) -> task<void> {
    co_await on.sleep(5); // the reset has begun
    std::vector<lease> held;
    while (on.bus.pool.available() > 0)
      held.push_back(on.bus.pool.try_acquire());
    co_await on.sleep(35);
  };
  co_await when_all(reset(x, out), hold(x));
}

TEST_CASE("usb: a port reset goes on when a look at it finds the hub's pool empty") {
  watch_bench x;
  REQUIRE(x.up);
  x.hm.plug(2, &x.bus.fn);
  io::result<speed> s = std::unexpected(io::error::closed);
  REQUIRE(x.bus.run(starved_reset(x, s)));
  CHECK(s.has_value());
  CHECK(x.driver.no_buffer() >= 2u);
}

task<void> hub_leaves(watch_bench& x) {
  co_await x.sleep(1000);
  CHECK(x.sink.log == "+1+3");
  x.bus.hc.detach();
  co_await x.sleep(1000);
}

TEST_CASE("usb: a lost hub ends the watch, and every device behind it is gone") {
  watch_bench x;
  REQUIRE(x.up);
  ecm_model other;
  x.hm.plug(1, &x.bus.fn);
  x.hm.plug(3, &other);
  REQUIRE(x.run(hub_leaves(x)));
  CHECK(x.end == io::error::not_connected);
  CHECK(x.sink.log == "+1+3-1-3");
  CHECK_EQ(x.watch.taken(), 0u);
}

TEST_CASE("usb: a hub that was not started is not watched") {
  watch_bench x;
  REQUIRE(x.up);
  x.driver.stop();
  REQUIRE(x.bus.run(watch_bench::watching(x)));
  CHECK(x.end == io::error::closed);
  CHECK_EQ(x.hm.status_reads, 0u);
}

} // namespace
