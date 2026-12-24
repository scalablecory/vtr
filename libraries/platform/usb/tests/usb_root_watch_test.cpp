// usb::root_watcher over the simulated controller, which has one root port: the contract
// (vtr/usb/testing/root_watch.hpp) with one run() and with two, the scratch buffer, and what a sink
// throws.
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vtr/allocators/testing/refused_frames.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/root_watch.hpp>
#include <vtr/usb/testing/root_watch.hpp>
#include <vtr/usb/testing/sim_host.hpp>

using namespace vtr;
using namespace vtr::usb;
using usb::testing::breaking;
using usb::testing::breaks;
using usb::testing::slow_device;
using usb::testing::detail::told_event;

namespace {

// The simulated controller, which can stop.
struct host : usb::testing::sim_host {
  bool on = true;
  [[nodiscard]] bool ready() const noexcept { return on; }
};

struct bed {
  static constexpr std::array<unsigned, 1> numbers{1};
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  host hc;
  fixed_buffer_pool<2048, 4> pool;

  host& controller() { return hc; }
  void plug(int, usb::testing::function& f) { hc.attach(&f); }
  void unplug(int) { hc.detach(); }
  bool enabled(int) { return hc.port().enabled; }
  bool poll() { return hc.poll(); }
  void halt() {
    hc.on = false;
    hc.detach();
    hc.shutdown();
  }
  lease buffer() { return pool.try_acquire(); }
};
using watch_case = usb::testing::detail::watch_case<bed>;
static_assert(sizeof(watch_case::watcher_type) <= 128);

std::string holds(int runs) {
  return usb::testing::root_watch_contract<refused_frames::emptied_pool>(
      [] { return std::make_unique<bed>(); }, runs);
}

} // namespace

TEST_CASE("usb root watch: the contract, with one run") { CHECK_EQ(holds(1), std::string()); }

TEST_CASE("usb root watch: the contract, with two runs") { CHECK_EQ(holds(2), std::string()); }

TEST_CASE("usb root watch: a configuration larger than scratch gets one try") {
  bed b;
  watch_case x(b);
  static std::array<std::byte, 64> small;
  x.scratch[0] = lease::borrow(small);
  usb::testing::bytes& configuration = x.devices[0].configurations[0];
  configuration.push_back(std::byte{60}); // a descriptor of the vendor's
  configuration.push_back(std::byte{0xff});
  configuration.resize(configuration.size() + 58);
  configuration[2] = static_cast<std::byte>(configuration.size());
  x.start();
  x.plug(0);
  x.go(5000);
  x.expect_failed(0, io::error::message_too_long, "it is told");
  x.expect(x.events.size() == 1, "once");
  CHECK_EQ(x.failed, std::string());
  CHECK_EQ(x.watcher.stats().tries, 1u);
  CHECK_EQ(x.watcher.stats().failures, 1u);
}

TEST_CASE("usb root watch: scratch is the caller's again, whatever was refused") {
  for (int at = 0; at < 60; ++at) {
    bed b;
    {
      watch_case x(b);
      x.start();
      const std::byte* const storage = x.scratch[0].storage();
      CHECK_EQ(b.pool.available(), 3u);
      x.plug(0);
      x.go(255); // its requests are next
      std::optional<refused_frames::emptied_pool> empty;
      int turn = 0;
      x.go(time::milliseconds(300), [&] {
        if (turn++ == at)
          empty.emplace();
      });
      empty.reset();
      x.go(1000);
      x.expect_up(0, "the device is connected");
      CHECK_EQ(x.failed, std::string());
      x.stop.request_cancel();
      x.go(5);
      REQUIRE(x.all_ended());
      CHECK(x.scratch[0].storage() == storage);
      CHECK_EQ(x.scratch[0].capacity(), 2048u);
      CHECK_EQ(b.pool.available(), 3u);
    }
    CHECK_EQ(b.pool.available(), 4u);
  }
}

namespace {

// Throws `throws` times out of each call it is told to.
struct thrower {
  int connected_throws = 0, gone_throws = 0, failed_throws = 0;
  int connects = 0, gones = 0, fails = 0;
  void connected(place, const device&, std::span<const std::byte>) {
    ++connects;
    if (connected_throws-- > 0)
      raise<out_of_space>(errc::no_buffer_space);
  }
  task<void> disconnected(place) {
    ++gones;
    if (gone_throws-- > 0)
      raise<out_of_space>(errc::no_buffer_space);
    co_return;
  }
  void failed(place, io::error) {
    ++fails;
    if (failed_throws-- > 0)
      raise<out_of_space>(errc::no_buffer_space);
  }
};

struct thrown_run : bed {
  thrower sink;
  root_watcher<host, exec::executor, thrower> watcher{hc, ex, sink};
  slow_device stick{1};
  io::cancel_source stop;
  lease scratch = buffer();
  bool done = false, threw = false;

  static task<void> guarded(thrown_run& x) {
    x.done = x.threw = false;
    try {
      co_await x.watcher.run(x.scratch, x.stop.token());
    } catch (const out_of_space&) {
      x.threw = true;
    }
    x.done = true;
  }
  void go(int ms) {
    for (int i = 0; i < ms; ++i) {
      while (ex.fire_timers() + ex.run_ready(64) > 0 || hc.poll()) {
      }
      world.wait(world.now() + time::milliseconds(1));
    }
  }
  ~thrown_run() {
    stop.request_cancel();
    go(10);
    hc.shutdown();
  }
};

} // namespace

TEST_CASE("usb root watch: what connected() throws comes out of run(), and the next goes on") {
  thrown_run x;
  x.sink.connected_throws = 1;
  x.hc.attach(&x.stick);
  start_detached(thrown_run::guarded(x));
  x.go(1000);
  CHECK(x.done);
  CHECK(x.threw);
  CHECK_EQ(x.sink.connects, 1);
  CHECK(!x.scratch.empty());
  start_detached(thrown_run::guarded(x));
  x.go(1000);
  CHECK_EQ(x.sink.connects, 1); // it was told
  x.hc.detach();
  x.go(500);
  CHECK_EQ(x.sink.gones, 1);
}

TEST_CASE("usb root watch: what failed() throws for a lack of addresses comes out of run()") {
  thrown_run x;
  auto& bus = x.watcher.bus();
  const auto take_all = [](auto& of, exec::executor& ex) -> task<void> {
    for (std::uint8_t a = 1; a <= max_address; ++a) {
      (void)co_await of.hold(ex, nullptr, 0, 0, {});
      of.given(a);
    }
  };
  start_detached(take_all(bus, x.ex));
  x.sink.failed_throws = 1;
  x.hc.attach(&x.stick);
  start_detached(thrown_run::guarded(x));
  x.go(1000);
  CHECK_EQ(x.sink.fails, 1);
  CHECK(x.done);
  CHECK(x.threw);
  CHECK_EQ(x.watcher.stats().no_memory, 1u);
  bus.give_back(7);
  start_detached(thrown_run::guarded(x));
  x.go(1000);
  CHECK_EQ(x.sink.connects, 1);
  CHECK_EQ(x.sink.fails, 1);
}

TEST_CASE("usb root watch: a disconnected() with no memory is called again") {
  thrown_run x;
  x.sink.gone_throws = 2;
  x.hc.attach(&x.stick);
  start_detached(thrown_run::guarded(x));
  x.go(1000);
  x.hc.detach();
  x.go(300);
  CHECK_EQ(x.sink.gones, 1);
  x.go(800);
  CHECK_EQ(x.sink.gones, 3);
  CHECK_EQ(x.watcher.stats().no_memory, 2u);
  CHECK(!x.done);
}

TEST_CASE("usb root watch: run() does not end before a refused disconnected() was called again") {
  thrown_run x;
  x.sink.gone_throws = 1;
  x.hc.attach(&x.stick);
  start_detached(thrown_run::guarded(x));
  x.go(1000);
  x.halt();
  x.go(150);
  CHECK_EQ(x.sink.gones, 1);
  CHECK(!x.done);
  x.go(800);
  CHECK_EQ(x.sink.gones, 2);
  CHECK(x.done);
  CHECK(!x.threw);
}
