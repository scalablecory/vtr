// usb::any_keyboard over the simulated controller, behind a hub: keys without anything beside it,
// its start, its end and its start again.
#include "any_bench.hpp"

#include <optional>
#include <vector>
#include <vtr/allocators/testing/refused_frames.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/any_keyboard.hpp>

using namespace vtr;
using namespace any_bench;

namespace {

using keys_bench = bench_of<usb::any_keyboard<host, exec::executor>>;

const usb::socket at_first{{1, 1}}, at_second{{1, 3}};

} // namespace

TEST_CASE("usb any_keyboard: the keys of every keyboard, with nothing beside it") {
  keys_bench b;
  b.run([](keys_bench& on) -> task<void> {
    CHECK_EQ(on.part.count(), 2u);
    type(on.first, "a");
    const usb::key first = co_await on.part.pressed();
    CHECK_EQ(first.ascii, 'a');
    CHECK(first.at == at_first);
    type(on.second, "b");
    const auto second = co_await on.part.pressed(io::cancel_token{});
    REQUIRE(second.has_value());
    CHECK_EQ(second->ascii, 'b');
    CHECK(second->at == at_second);
    io::cancel_source stop;
    typename exec::executor::deadline end(on.time, stop, on.time.now() + seconds(1));
    const auto none = co_await on.part.pressed(stop.token());
    CHECK(!none.has_value());
  }(b));
}

TEST_CASE(
    "usb any_keyboard: a wait before start(), and one that close() ends, are told as closed") {
  keys_bench b;
  b.run([](keys_bench& on) -> task<void> {
    co_await on.part.close();
    CHECK_EQ(on.part.count(), 0u);
    std::optional<errc> why;
    try {
      (void)co_await on.part.pressed();
    } catch (const vtr::state_conflict& e) {
      why = e.code();
    }
    CHECK(why == errc::closed);
  }(b));
  keys_bench other;
  other.run([](keys_bench& on) -> task<void> {
    std::optional<errc> why;
    start_detached([](keys_bench& of, std::optional<errc>& out) -> task<void> {
      try {
        (void)co_await of.part.pressed();
      } catch (const vtr::state_conflict& e) {
        out = e.code();
      }
    }(on, why));
    co_await on.sleep(seconds(1));
    CHECK(!why);
    co_await on.part.close();
    co_await on.sleep(milliseconds(1));
    CHECK(why == errc::closed);
  }(other));
}

TEST_CASE("usb any_keyboard: it starts again after a stop of its controller, and after close()") {
  keys_bench b;
  b.run([](keys_bench& on) -> task<void> {
    for (int round = 0; round < 10; ++round) { // more often than there are buffers
      if (round % 2 == 0) {
        co_await on.part.close(); // the hub and the keyboards stay plugged in, and enabled
        CHECK(on.port.port().enabled);
      } else {
        on.port.on = false;
        on.port.detach();
        co_await on.sleep(seconds(1));
        on.port.on = true;
        on.port.attach(&on.hub);
      }
      on.part.start();
      on.part.start(); // nothing
      co_await on.sleep(seconds(5));
      CHECK_EQ(on.part.count(), 2u);
      type(on.first, "a");
      const usb::key key = co_await on.part.pressed();
      CHECK_EQ(key.ascii, 'a');
    }
  }(b));
}

TEST_CASE("usb any_keyboard: a start without memory or a buffer throws, and works later") {
  keys_bench b;
  const auto start = [&b] {
    try {
      b.part.start();
    } catch (const vtr::out_of_space& e) {
      return e.code() == errc::no_buffer_space || e.code() == errc::no_space;
    }
    return false;
  };
  {
    const refused_frames::emptied_pool none;
    CHECK(start());
  }
  {
    std::vector<lease> taken;
    while (b.buffers.available() != 0)
      taken.push_back(b.buffers.try_acquire());
    CHECK(start());
  }
  b.run([](keys_bench& on) -> task<void> {
    type(on.first, "a");
    const usb::key key = co_await on.part.pressed();
    CHECK_EQ(key.ascii, 'a');
  }(b));
}

TEST_CASE("usb any_keyboard: without a pool of the program's it brings its buffers") {
  sim::world world;
  sim::virtual_clock clock(world);
  exec::executor time{time::clock_ref(clock)};
  host port;
  hub_model hub{4};
  keyboard_model plugged;
  hub.plug(1, &plugged);
  port.attach(&hub);
  usb::any_keyboard keyboard(port, time);
  keyboard.start();
  world.after(seconds(900), [] { vtr::panic("a wait of this test never ended"); });
  type(plugged, "a");
  const auto typed = [](auto& from) -> task<char> {
    const usb::key key = co_await from.pressed();
    co_await from.close();
    co_return key.ascii;
  };
  CHECK_EQ(exec::run(time, typed(keyboard), world, port), 'a');
  port.shutdown();
}

TEST_CASE("usb any_keyboard: a second task that waits panics") {
  const auto [ended, why] = vtr::testing::panics_with([] {
    keys_bench b;
    b.run([](keys_bench& on) -> task<void> {
      start_detached([](keys_bench& of) -> task<void> { (void)co_await of.part.pressed(); }(on));
      (void)co_await on.part.pressed();
    }(b));
  });
  CHECK(ended);
  CHECK(why.contains("two tasks wait"));
}
