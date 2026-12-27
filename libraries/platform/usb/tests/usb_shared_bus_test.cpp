// usb::shared_bus over the simulated controller: two hubs, one behind the other, whose ports are
// enumerated one after the other and at the same time. One device at address 0, whatever an
// enumeration ends with (vtr/usb/testing/next_port.hpp), and no address twice.
#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vtr/allocators/testing/refused_frames.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/hub_watch.hpp>
#include <vtr/usb/shared_bus.hpp>
#include <vtr/usb/testing/next_port.hpp>
#include <vtr/usb/testing/sim_host.hpp>

using namespace vtr;
using namespace vtr::usb;
using usb::testing::breaking;
using usb::testing::breaks;
using usb::testing::hub_model;
using usb::testing::named_device;
using usb::testing::sim_host;

namespace {

using shared = shared_bus<sim_host>;
using pool_type = fixed_buffer_pool<2048, 16>;
using hub = hub_device<shared, exec::executor, pool_type>;

constexpr io::error none{};

// A hub on the root port, and one on that hub's port 1, both started.
struct bed {
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  sim_host hc;
  shared bus{hc};
  pool_type pool;
  breaking<hub_model> outer_model{std::uint8_t{4}}, inner_model{std::uint8_t{4}};
  device outer_device, inner_device;
  std::optional<hub> outer{std::in_place, bus, ex, pool}, inner{std::in_place, bus, ex, pool};
  int turns = 0;

  bed() {
    hc.attach(&outer_model);
    outer_model.plug(1, &inner_model);
    io::result<void> up{};
    REQUIRE(run(start(*this, up)));
    REQUIRE(up.has_value());
  }
  ~bed() {
    CHECK(outer_model.seen > 0);
    hc.shutdown();
  }
  static task<void> start(bed& x, io::result<void>& out) {
    lease scratch = x.buffer();
    out = co_await enumerate_root(x.bus, x.hc, x.ex, 1, scratch, x.outer_device, {});
    if (out)
      out = co_await x.outer->start(x.outer_device, {});
    if (out)
      out = co_await x.outer->enumerate_port(1, 2, scratch, x.inner_device, {});
    if (out)
      out = co_await x.inner->start(x.inner_device, {});
  }

  // False if `t` does not end, or spins. `disturb` is called at turn `at`.
  bool run(task<void> t, int at = -1, const std::function<void()>& disturb = {}) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    for (turns = 0; !hook.done; ++turns) {
      if (turns == 200'000)
        return false;
      if (turns == at)
        disturb();
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(32) > 0;
      progress |= bus.poll();
      if (progress)
        continue;
      const time::instant next = ex.next_timer();
      if (next == time::instant::max())
        return false;
      world.wait(next);
    }
    return true;
  }
  lease buffer() { return pool.try_acquire(); }
};

// How one enumeration ended, and when.
struct ended {
  device found;
  io::error error = none;
  time::instant at{};
  bool ok = false;
};
task<void> enumerate_on(bed& x, hub& on, std::uint8_t port, std::uint8_t address, ended& out,
                        io::cancel_token stop = {}) {
  lease scratch = x.buffer();
  const auto r = co_await on.enumerate_port(port, address, scratch, out.found, stop);
  out.ok = r.has_value();
  out.error = r ? none : r.error();
  out.at = x.world.now();
}
ended one(bed& x, hub& on, std::uint8_t port, std::uint8_t address) {
  ended out;
  REQUIRE(x.run(enumerate_on(x, on, port, address, out)));
  return out;
}
// Leaves the device on port `port` of `on` at address 0: it stalls its first request, and the
// hub the one after, which is to turn the port off.
void leave_at_zero(bed& x, hub& on, breaking<hub_model>& model, std::uint8_t port,
                   named_device& device) {
  device.how = breaks::stall;
  device.other_at_zero = [&] {
    model.how = breaks::stall;
    model.at = model.seen;
    return false;
  };
  const ended broken = one(x, on, port, 0);
  CHECK(!broken.ok);
  REQUIRE(model.port_[port].enabled);
  CHECK_EQ(device.address, 0);
  CHECK(x.bus.owed());
  device.other_at_zero = {};
  device.how = model.how = breaks::never;
}

// Port 2 of one hub, then port 2 of the other: `OuterFirst` says which one is first.
template <bool OuterFirst>
struct two_hubs : bed {
  hub& on(int which) { return (which == 0) == OuterFirst ? *outer : *inner; }
  breaking<hub_model>& model(int which) {
    return (which == 0) == OuterFirst ? outer_model : inner_model;
  }
  // The bus chooses the address: the one the contract names may still be another device's.
  task<io::result<void>> bring_up(int which, std::uint8_t, lease& scratch, device& into,
                                  io::cancel_token stop) {
    return on(which).enumerate_port(2, 0, scratch, into, stop);
  }
  void plug(int which, named_device& f) { model(which).plug(2, &f); }
  void unplug(int which) { model(which).unplug(2); }
  bool enabled(int which) { return model(which).port_[2].enabled; }
  auto& first_hub() { return model(0); }
};
// Ports 2 and 3 of one hub.
struct one_hub : bed {
  task<io::result<void>> bring_up(int which, std::uint8_t, lease& scratch, device& into,
                                  io::cancel_token stop) {
    return outer->enumerate_port(static_cast<std::uint8_t>(2 + which), 0, scratch, into, stop);
  }
  void plug(int which, named_device& f) {
    outer_model.plug(static_cast<std::uint8_t>(2 + which), &f);
  }
  void unplug(int which) { outer_model.unplug(static_cast<std::uint8_t>(2 + which)); }
  bool enabled(int which) { return outer_model.port_[2 + which].enabled; }
  auto& first_hub() { return outer_model; }
};

template <class Bed>
std::string holds() {
  return usb::testing::next_port_contract<refused_frames::emptied_pool>(
      [] { return std::make_unique<Bed>(); });
}

} // namespace

TEST_CASE("usb shared bus: however an enumeration ends, a hub's next port gives its own device") {
  CHECK_EQ(holds<one_hub>(), std::string());
}

TEST_CASE("usb shared bus: however an enumeration ends on a hub, the hub behind it is not mixed "
          "up") {
  CHECK_EQ(holds<two_hubs<true>>(), std::string());
}

TEST_CASE("usb shared bus: however an enumeration ends on a hub, the hub before it is not mixed "
          "up") {
  CHECK_EQ(holds<two_hubs<false>>(), std::string());
}

TEST_CASE("usb shared bus: ports of two hubs enumerated at once take turns at address 0") {
  bed x;
  std::array<named_device, 4> devices{named_device(1), named_device(2), named_device(3),
                                      named_device(4)};
  const std::array<hub_model::port*, 4> ports{&x.outer_model.port_[2], &x.outer_model.port_[3],
                                              &x.inner_model.port_[1], &x.inner_model.port_[4]};
  for (std::size_t i = 0; i < devices.size(); ++i)
    devices[i].other_at_zero = [&, i] {
      for (std::size_t other = 0; other < devices.size(); ++other)
        if (other != i && ports[other]->enabled && devices[other].address == 0)
          return true;
      return false;
    };
  x.outer_model.plug(2, &devices[0]);
  x.outer_model.plug(3, &devices[1]);
  x.inner_model.plug(1, &devices[2]);
  x.inner_model.plug(4, &devices[3]);
  std::array<ended, 4> r;
  REQUIRE(x.run([](bed& at, std::array<ended, 4>& out) -> task<void> {
    co_await when_all(
        enumerate_on(at, *at.outer, 2, 0, out[0]), enumerate_on(at, *at.outer, 3, 0, out[1]),
        enumerate_on(at, *at.inner, 1, 0, out[2]), enumerate_on(at, *at.inner, 4, 0, out[3]));
  }(x, r)));
  for (std::size_t i = 0; i < devices.size(); ++i) {
    CHECK(r[i].ok);
    CHECK_EQ(r[i].found.descriptor.product, devices[i].number);
    CHECK_EQ(r[i].found.address, devices[i].address);
    CHECK_EQ(devices[i].collisions, 0u);
    CHECK(x.bus.in_use(devices[i].address));
    for (std::size_t other = 0; other < i; ++other)
      CHECK(devices[i].address != devices[other].address);
  }
}

TEST_CASE("usb shared bus: a device that is silent after its address holds up no other") {
  bed x;
  named_device silent(1), other(2);
  silent.how = breaks::silent;
  silent.at = 2; // after the first read and SET_ADDRESS
  x.outer_model.plug(2, &silent);
  x.inner_model.plug(2, &other);
  ended first, second;
  const time::instant began = x.world.now();
  REQUIRE(x.run([](bed& at, ended& a, ended& b) -> task<void> {
    co_await when_all(enumerate_on(at, *at.outer, 2, 0, a), enumerate_on(at, *at.inner, 2, 0, b));
  }(x, first, second)));
  CHECK(!first.ok);
  CHECK(first.at - began >= request_limit);
  CHECK(second.ok);
  CHECK(second.at - began < time::milliseconds(200));
  CHECK(!x.outer_model.port_[2].enabled); // turned off, and its address free again
  CHECK_EQ(x.outer_model.port_[2].child, &silent);
  CHECK_EQ(second.found.address, 126);
  CHECK(!x.bus.in_use(127));
}

TEST_CASE("usb shared bus: a stop ends the wait for address 0") {
  bed x;
  named_device silent(1), other(2);
  silent.how = breaks::silent;
  x.outer_model.plug(2, &silent);
  x.inner_model.plug(2, &other);
  ended first, second;
  io::cancel_source stop;
  const time::instant began = x.world.now();
  x.world.after(time::seconds(1), [&] { stop.request_cancel(); });
  REQUIRE(x.run([](bed& at, ended& a, ended& b, io::cancel_token t) -> task<void> {
    co_await when_all(enumerate_on(at, *at.outer, 2, 0, a),
                      enumerate_on(at, *at.inner, 2, 0, b, t));
  }(x, first, second, stop.token())));
  CHECK_EQ(second.error, io::error::canceled);
  CHECK(second.at - began <= time::milliseconds(1010));
  CHECK_EQ(other.seen, 0u);
  CHECK(!first.ok);
  CHECK(one(x, *x.inner, 2, 0).ok); // the turn that was not taken is nobody's
}

TEST_CASE("usb shared bus: an address in use is refused, and the port's own may be given again") {
  bed x;
  named_device a(1), b(2);
  x.outer_model.plug(2, &a);
  x.inner_model.plug(2, &b);
  CHECK(one(x, *x.outer, 2, 9).ok);
  for (const std::uint8_t taken : {std::uint8_t{1}, std::uint8_t{2}, std::uint8_t{9}}) {
    CHECK_EQ(one(x, *x.inner, 2, taken).error, io::error::invalid_argument);
    CHECK_EQ(b.seen, 0u);
  }
  CHECK_EQ(one(x, *x.inner, 2, 128).error, io::error::invalid_argument);
  CHECK_EQ(a.address, 9);
  CHECK(one(x, *x.outer, 2, 9).ok);
  CHECK(one(x, *x.outer, 2, 10).ok);
  CHECK(!x.bus.in_use(9));
  CHECK(one(x, *x.inner, 2, 9).ok);
  x.inner->forget(2);
  CHECK(!x.bus.in_use(9));
  x.bus.give_back(0); // nobody's
  CHECK(x.bus.in_use(0));
  CHECK(!x.bus.in_use(200));
}

TEST_CASE("usb shared bus: with all 127 addresses in use the next device is refused") {
  bed x;
  named_device a(1);
  x.outer_model.plug(2, &a);
  for (std::uint8_t address = 3; address <= max_address; ++address) { // the hubs have 1 and 2
    REQUIRE(x.run([](bed& at) -> task<void> {
      CHECK((co_await at.bus.hold(at.ex, nullptr, 0, 0, {})).has_value());
    }(x)));
    x.bus.given(address);
  }
  CHECK_EQ(one(x, *x.outer, 2, 0).error, io::error::no_buffer_space);
  CHECK_EQ(a.seen, 0u);
  CHECK(!x.outer_model.port_[2].enabled);
  for (const std::uint8_t freed : {std::uint8_t{64}, std::uint8_t{3}}) {
    x.bus.give_back(freed);
    named_device next(2);
    const std::uint8_t port = freed == 64 ? 2 : 3;
    if (port == 3)
      x.outer_model.plug(port, &next);
    const ended r = one(x, *x.outer, port, 0);
    CHECK(r.ok);
    CHECK_EQ(r.found.address, freed);
    if (port == 3)
      x.outer_model.unplug(port);
  }
}

TEST_CASE("usb shared bus: a port left at address 0 is turned off before any other's reset") {
  bed x;
  named_device left(1), next(2);
  x.outer_model.plug(2, &left);
  x.inner_model.plug(2, &next);
  leave_at_zero(x, *x.outer, x.outer_model, 2, left);
  next.other_at_zero = [&] { return x.outer_model.port_[2].enabled && left.address == 0; };
  // As long as the hub refuses, nobody is enumerated.
  x.outer_model.how = breaks::stall;
  x.outer_model.at = x.outer_model.seen;
  CHECK(!one(x, *x.inner, 2, 0).ok);
  CHECK_EQ(next.seen, 0u);
  CHECK(!x.inner_model.port_[2].enabled);
  x.outer_model.how = breaks::never;
  const ended r = one(x, *x.inner, 2, 0);
  CHECK(r.ok);
  CHECK_EQ(r.found.descriptor.product, next.number);
  CHECK_EQ(next.collisions, 0u);
  CHECK(!x.outer_model.port_[2].enabled);
  CHECK(!x.bus.owed());
}

TEST_CASE("usb shared bus: a hub that is gone owes nothing") {
  bed x;
  named_device left(1), next(2);
  x.inner_model.plug(2, &left);
  x.outer_model.plug(2, &next);
  leave_at_zero(x, *x.inner, x.inner_model, 2, left);
  x.outer_model.unplug(1); // the inner hub
  x.outer->forget(1);
  CHECK(!x.bus.owed());
  CHECK(one(x, *x.outer, 2, 0).ok);
}

TEST_CASE("usb shared bus: a hub that is pulled out blocks nobody before its loss is known") {
  bed x;
  named_device left(1), next(2);
  x.inner_model.plug(2, &left);
  x.outer_model.plug(2, &next);
  leave_at_zero(x, *x.inner, x.inner_model, 2, left);
  x.outer_model.unplug(1); // the inner hub, whose address nobody has given back
  CHECK(x.bus.owed());
  CHECK(one(x, *x.outer, 2, 0).ok);
  CHECK(!x.bus.owed());
}

TEST_CASE("usb shared bus: a port that was turned off is not turned off again") {
  bed x;
  named_device broken(1), next(2);
  broken.how = breaks::stall;
  x.outer_model.plug(2, &broken);
  x.inner_model.plug(2, &next);
  CHECK(!one(x, *x.outer, 2, 0).ok);
  CHECK(!x.bus.owed());
  CHECK(one(x, *x.inner, 2, 0).ok);
  CHECK_EQ(x.outer_model.disables, 1u);
}

TEST_CASE("usb shared bus: a port that may still be in its reset is left there for its longest "
          "time") {
  bed x;
  named_device left(1), next(2);
  x.outer_model.plug(2, &left);
  x.inner_model.plug(2, &next);
  x.outer_model.how = breaks::lost_answer;
  x.outer_model.at = x.outer_model.seen + 2; // after the port's status and its change bit
  // While it is waited for, the hub breaks once more: at the request to turn the port off.
  const time::instant began = x.world.now();
  x.world.after(time::milliseconds(10), [&] {
    x.outer_model.how = breaks::stall;
    x.outer_model.at = x.outer_model.seen;
  });
  const ended first = one(x, *x.outer, 2, 0);
  CHECK(!first.ok);
  CHECK(first.at - began >= hub_reset_longest);
  CHECK_EQ(x.outer_model.resets, 2u); // the inner hub's port and this one
  CHECK_EQ(x.outer_model.disables, 0u);
  REQUIRE(x.bus.owed());
  // The next one does not know when that reset was.
  unsigned early = 1;
  x.world.after(time::milliseconds(19), [&] { early = x.outer_model.disables; });
  CHECK(one(x, *x.inner, 2, 0).ok);
  CHECK_EQ(early, 0u);
  CHECK_EQ(x.outer_model.disables, 1u);
}

TEST_CASE("usb shared bus: a hub that is driven no more still turns its port off") {
  bed x;
  named_device left(1), next(2);
  x.inner_model.plug(2, &left);
  x.outer_model.plug(2, &next);
  leave_at_zero(x, *x.inner, x.inner_model, 2, left);
  x.inner.reset();
  x.inner_device = device{}; // it may go with its hub_device
  CHECK(x.bus.owed());
  const ended r = one(x, *x.outer, 2, 0);
  CHECK(r.ok);
  CHECK_EQ(r.found.descriptor.product, next.number);
  CHECK(!x.inner_model.port_[2].enabled);
}

namespace {
// Starts the inner hub at the device it is.
io::result<void> start_inner(bed& x) {
  io::result<void> up{};
  REQUIRE(x.run([](bed& at, io::result<void>& out) -> task<void> {
    out = co_await at.inner->start(at.inner_device, {});
  }(x, up)));
  return up;
}
} // namespace

TEST_CASE("usb shared bus: a hub that is driven again knows the port it had left") {
  bed x;
  named_device left(1);
  x.inner_model.plug(2, &left);
  leave_at_zero(x, *x.inner, x.inner_model, 2, left);
  x.inner.reset();
  x.inner.emplace(x.bus, x.ex, x.pool);
  CHECK(start_inner(x).has_value());
  CHECK(x.bus.owes(&x.inner_device.ep0, 2));
  CHECK(one(x, *x.inner, 2, 0).ok);
  CHECK_EQ(x.inner_model.disables, 0u); // its reset sees to it: nothing is asked first
  CHECK(!x.bus.owed());
}

TEST_CASE("usb shared bus: a hub that is asked to turn a port off is busy") {
  bed x;
  named_device left(1), next(2);
  x.inner_model.plug(2, &left);
  x.outer_model.plug(2, &next);
  leave_at_zero(x, *x.inner, x.inner_model, 2, left);
  x.inner_model.how = breaks::silent;
  x.inner_model.at = x.inner_model.seen;
  hub other(x.bus, x.ex, x.pool); // for the same device
  io::result<void> again{}, by_other{};
  ended waited;
  bool busy = false;
  CHECK(!x.inner->busy() && !x.outer->busy()); // the outer one is, too, while its port waits:
  x.world.after(time::milliseconds(100), [&] { busy = x.inner->busy() && x.outer->busy(); });
  REQUIRE(x.run(
      [](bed& at, hub& second, ended& a, io::result<void>& b, io::result<void>& c) -> task<void> {
        co_await when_all(
            enumerate_on(at, *at.outer, 2, 0, a),
            [](bed& on, hub& also, io::result<void>& d, io::result<void>& e) -> task<void> {
              co_await on.ex.sleep_for(time::milliseconds(200));
              d = co_await on.inner->start(on.inner_device, {});
              e = co_await also.start(on.inner_device, {});
            }(at, second, b, c));
      }(x, other, waited, again, by_other)));
  CHECK(busy);
  CHECK(!waited.ok);
  REQUIRE(!again);
  CHECK_EQ(again.error(), io::error::invalid_argument);
  REQUIRE(!by_other);
  CHECK_EQ(by_other.error(), io::error::invalid_argument);
  CHECK(!x.inner->busy() && !x.outer->busy());
  CHECK(x.bus.owed());
}

TEST_CASE("usb shared bus: a hub that owes a port is not asked before its own reset") {
  bed x;
  named_device left(1);
  x.inner_model.plug(2, &left);
  leave_at_zero(x, *x.inner, x.inner_model, 2, left);
  const unsigned seen = x.inner_model.seen;
  CHECK(one(x, *x.outer, 1, 0).ok);
  CHECK_EQ(x.inner_model.seen - seen, 3u); // its own enumeration
  CHECK(!x.bus.owed());
}

TEST_CASE("usb shared bus: a hub gives its ports' addresses back when it is started again or "
          "destroyed") {
  bed x;
  named_device a(1);
  x.inner_model.plug(2, &a);
  for (const bool destroyed : {false, true}) {
    REQUIRE(one(x, *x.inner, 2, 20).ok);
    CHECK(x.bus.in_use(20));
    if (destroyed) {
      x.inner.reset();
    } else {
      const ended r = one(x, *x.outer, 1, 0);
      REQUIRE(r.ok);
      x.inner_device = r.found;
      CHECK(start_inner(x).has_value());
    }
    CHECK(!x.bus.in_use(20));
  }
}

namespace {

// What is on a hub's ports, at addresses that the bus chooses.
struct sink {
  hub* on;
  bed* with;
  device found{};
  bool take = true;
  int gone = 0, came = 0;
  std::uint8_t while_gone = 0; // the address, if it was still in use as disconnected() ended

  task<bool> connected(std::uint8_t port, io::cancel_token stop) {
    lease scratch = with->buffer();
    const auto r = co_await on->enumerate_port(port, 0, scratch, found, stop);
    came += r.has_value();
    co_return r.has_value() && take;
  }
  task<void> disconnected(std::uint8_t) {
    co_await with->ex.sleep_for(time::milliseconds(50)); // its user ends
    while_gone = with->bus.in_use(found.address) ? found.address : std::uint8_t{0};
    ++gone;
  }
};

} // namespace

TEST_CASE("usb shared bus: hub_watcher gives an address back once the sink has let go of it") {
  for (const bool take : {true, false}) {
    bed x;
    named_device a(1);
    x.inner_model.plug(2, &a);
    sink told{&*x.inner, &x};
    told.take = take;
    hub_watcher watch(*x.inner, told);
    io::cancel_source stop;
    x.world.after(time::seconds(1), [&] {
      CHECK_EQ(told.came, 1);
      CHECK_EQ(x.bus.in_use(127), take);
      x.inner_model.unplug(2);
    });
    x.world.after(time::seconds(2), [&] { stop.request_cancel(); });
    REQUIRE(x.run([](auto& watcher, io::cancel_token t) -> task<void> {
      (void)co_await watcher.run(t);
    }(watch, stop.token())));
    CHECK_EQ(told.gone, take ? 1 : 0);
    CHECK_EQ(told.while_gone, take ? 127 : 0);
    CHECK(!x.bus.in_use(127));
  }
}

static_assert(host_controller<shared>);
static_assert(shares_bus<shared> && !shares_bus<sim_host>);
