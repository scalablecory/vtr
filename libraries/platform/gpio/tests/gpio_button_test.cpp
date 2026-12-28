// gpio/button.hpp on the simulated bank: what counts as a press and when it is reported, what
// is lost on purpose, every way a wait can end, and what is left behind afterwards.
#include <cstdint>
#include <utility>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/gpio/button.hpp>
#include <vtr/gpio/sim.hpp>
#include <vtr/io/within.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using gpio::error;
using gpio::pressed_is;
using time::milliseconds;

namespace {

using pins_type = gpio::sim::bank<8>;
using pin_type = pins_type::pin<gpio::static_index<4>>;
using button_type = gpio::button<pin_type, exec::executor>;

struct bench {
  sim::world world{1};
  sim::virtual_clock clock{world};
  exec::executor time{vtr::time::clock_ref(clock)};
  pins_type pins;
  pin_type pin = *pins.take_input<4>(gpio::pull::up);
  io::cancel_source stop;

  // The pin's level at a time in milliseconds.
  void at(int ms, bool level) {
    world.after(milliseconds(ms), [this, level] { pins.drive(4, level); });
  }
  void stop_at(int ms) {
    world.after(milliseconds(ms), [this] { stop.request_cancel(); });
  }
  [[nodiscard]] int now_ms() { return static_cast<int>(time.now().ns / 1'000'000); }
  template <class T>
  T run(task<T> work) {
    return exec::run(time, std::move(work), world, pins);
  }
};

struct log {
  std::vector<int> presses; // when each was reported, in milliseconds
  error end = error::fault;
};

// Every press until the wait ends; after each one the task is elsewhere for `busy_ms`.
task<log> presses(bench& b, button_type& button, int busy_ms = 0) {
  log out;
  for (;;) {
    const auto press = co_await button.pressed(b.stop.token());
    if (!press) {
      out.end = press.error();
      co_return out;
    }
    out.presses.push_back(b.now_ms());
    if (busy_ms != 0)
      (void)co_await b.time.sleep_until(b.time.now() + milliseconds(busy_ms));
  }
}
task<gpio::result<void>> one_press(button_type& button, io::cancel_token stop = {}) {
  co_return co_await button.pressed(stop);
}
task<void> abandoned(button_type& button) { (void)co_await button.pressed(); }

} // namespace

TEST_CASE("button: a press that bounces counts once, 20 ms after its last bounce") {
  bench b;
  button_type button(b.pin, b.time);
  for (int i = 0; i <= 8; ++i) {
    b.at(100 + i, i % 2 != 0); // down for good at 108
    b.at(300 + i, i % 2 == 0); // up for good at 308
  }
  b.at(500, false);
  b.stop_at(1000);
  const log seen = b.run(presses(b, button));
  CHECK(seen.presses == std::vector<int>({128, 520}));
  CHECK_EQ(seen.end, error::canceled);
}

TEST_CASE("button: down at the first call counts after it was let go") {
  bench b;
  b.pins.drive(4, false);
  button_type button(b.pin, b.time);
  b.at(50, true); // slips for a moment
  b.at(55, false);
  b.at(100, true);
  b.at(200, false);
  b.stop_at(1000);
  CHECK(b.run(presses(b, button)).presses == std::vector<int>({220}));
}

TEST_CASE("button: a touch shorter than 20 ms is none, and neither is a gap in a press") {
  bench b;
  button_type button(b.pin, b.time);
  b.at(100, false);
  b.at(119, true);
  b.at(200, false); // a press
  b.at(300, true);  // that slips for a moment
  b.at(315, false);
  b.stop_at(1000);
  CHECK(b.run(presses(b, button)).presses == std::vector<int>({220}));
}

TEST_CASE("button: a button that is high when pressed") {
  bench b;
  b.pins.drive(4, false);
  button_type button(b.pin, b.time, pressed_is::high);
  b.at(100, true);
  b.at(200, false);
  b.stop_at(1000);
  CHECK(b.run(presses(b, button)).presses == std::vector<int>({120}));
}

TEST_CASE("button: a press that came and went while nobody waited is lost") {
  bench b;
  button_type button(b.pin, b.time);
  b.at(100, false); // reported at 120, then the task is busy until 620
  b.at(200, true);
  b.at(300, false); // came and went
  b.at(400, true);
  b.at(800, false);
  b.stop_at(1000);
  CHECK(b.run(presses(b, button, 500)).presses == std::vector<int>({120, 820}));
}

TEST_CASE("button: one that went down while nobody waited, and still is, counts") {
  bench b;
  button_type button(b.pin, b.time);
  b.at(100, false);
  b.at(200, true);
  b.stop_at(250);
  CHECK(b.run(presses(b, button)).presses == std::vector<int>({120}));
  b.pins.drive(4, false);
  REQUIRE(b.run(one_press(button)).has_value());
  CHECK_EQ(b.now_ms(), 270);
}

TEST_CASE("button: a stop between a bounce and its rest loses no press") {
  bench b;
  button_type button(b.pin, b.time);
  b.at(100, false);
  b.stop_at(110);
  CHECK_EQ(b.run(one_press(button, b.stop.token())).error_or(error::fault), error::canceled);
  CHECK_EQ(b.now_ms(), 110);
  REQUIRE(b.run(one_press(button)).has_value()); // it is still down
  CHECK_EQ(b.now_ms(), 130);
}

TEST_CASE("button: a pin without edges is the first call's error, and each one's after it") {
  bench b;
  b.pins.no_edges(4);
  button_type button(b.pin, b.time);
  CHECK_EQ(b.run(one_press(button)).error_or(error::fault), error::unsupported);
  CHECK_EQ(b.run(one_press(button)).error_or(error::fault), error::unsupported);
}

TEST_CASE("button: a pin that is switched off meanwhile ends the wait") {
  bench b;
  button_type button(b.pin, b.time);
  b.world.after(milliseconds(50), [&b] { b.pin.disarm(); });
  CHECK_EQ(b.run(one_press(button)).error_or(error::fault), error::disarmed);
}

TEST_CASE("button: the pin's edges are on from the first call to the button's end") {
  bench b;
  {
    button_type button(b.pin, b.time);
    CHECK_EQ(b.pins.state(4).hw_armed, gpio::edge::none);
    b.stop.request_cancel();
    CHECK_EQ(b.run(one_press(button, b.stop.token())).error_or(error::fault), error::canceled);
    CHECK_EQ(b.pins.state(4).hw_armed, gpio::edge::both);
  }
  CHECK_EQ(b.pins.state(4).hw_armed, gpio::edge::none);
}

namespace {

// How each press was: let go within 300 ms, or held; and when the button came up.
struct way {
  bool held;
  int known_ms, up_ms;
  bool operator==(const way&) const = default;
};
task<std::vector<way>> ways(bench& b, button_type& button) {
  std::vector<way> out;
  while (co_await button.pressed(b.stop.token())) {
    const auto brief =
        co_await io::within(b.time, milliseconds(300), b.stop.token(),
                            [&](io::cancel_token stop) { return button.released(stop); });
    out.push_back({!brief && brief.error() == error::timed_out, b.now_ms(), 0});
    if (!co_await button.released(b.stop.token()))
      break;
    out.back().up_ms = b.now_ms();
  }
  co_return out;
}
// Waits for the button to be up, and says when it was.
task<int> up_at(bench& b, button_type& button) {
  const auto up = co_await button.released(b.stop.token());
  co_return up ? b.now_ms() : -static_cast<int>(up.error());
}
task<void> elsewhere(bench& b, int ms) {
  (void)co_await b.time.sleep_until(b.time.now() + milliseconds(ms));
}
} // namespace

TEST_CASE("button: a short press, a long one and a double one are told apart by released()") {
  bench b;
  button_type button(b.pin, b.time);
  b.at(100, false);
  b.at(200, true);
  b.at(203, false); // it bounces while it is let go
  b.at(207, true);
  b.at(1000, false); // long
  b.at(2000, true);
  b.at(3000, false); // twice
  b.at(3060, true);
  b.at(3120, false);
  b.at(3180, true);
  b.stop_at(5000);
  CHECK(b.run(ways(b, button)) ==
        std::vector<way>(
            {{false, 227, 227}, {true, 1320, 2020}, {false, 3080, 3080}, {false, 3200, 3200}}));
}

TEST_CASE("button: released() returns at once when the button is up, and at its first call too") {
  bench b;
  {
    button_type button(b.pin, b.time);
    CHECK_EQ(b.run(up_at(b, button)), 0);
    CHECK_EQ(b.run(up_at(b, button)), 0);
    CHECK_EQ(b.pins.state(4).hw_armed, gpio::edge::both);
  }
  b.pins.drive(4, false); // and one that is down at its first call is waited for
  button_type button(b.pin, b.time);
  b.at(50, true);
  CHECK_EQ(b.run(up_at(b, button)), 70);
}

TEST_CASE("button: a press that nobody waited for is seen by released(), and is still a press") {
  bench b;
  button_type button(b.pin, b.time);
  CHECK_EQ(b.run(up_at(b, button)), 0);
  b.at(10, false);
  b.run(elsewhere(b, 100));
  b.at(100, true); // at 200
  CHECK_EQ(b.run(up_at(b, button)), 220);
  b.at(100, false);
  b.run(elsewhere(b, 200)); // at 420
  REQUIRE(b.run(one_press(button)).has_value());
  CHECK_EQ(b.now_ms(), 440);
}

TEST_CASE("button: a second press that lasts counts if a wait has seen the button up between") {
  for (const bool looks : {false, true}) {
    bench b;
    button_type button(b.pin, b.time);
    b.at(100, false);
    b.at(200, true);
    b.at(300, false); // to the end
    REQUIRE(b.run(one_press(button)).has_value());
    b.run(elsewhere(b, 81)); // at 201
    if (looks) {
      REQUIRE(b.run(up_at(b, button)) == 221);
    }
    b.run(elsewhere(b, 200));
    b.stop_at(500);
    CHECK_EQ(b.run(presses(b, button)).presses.size(), looks ? 1u : 0u);
  }
}

TEST_CASE("button: released() waits for the rest of a bounce that a stop cut short") {
  bench b;
  button_type button(b.pin, b.time);
  b.at(100, false);
  b.at(200, true);
  REQUIRE(b.run(one_press(button)).has_value());
  b.stop_at(90); // at 210, 10 ms after it came up
  CHECK_EQ(b.run(up_at(b, button)), -static_cast<int>(error::canceled));
  CHECK_EQ(b.now_ms(), 210);
  b.stop.reset();
  CHECK_EQ(b.run(up_at(b, button)), 230);
}

TEST_CASE("button: released() has the errors of pressed()") {
  bench b;
  b.pins.no_edges(4);
  button_type button(b.pin, b.time);
  CHECK_EQ(b.run(up_at(b, button)), -static_cast<int>(error::unsupported));
}

TEST_CASE("button: a wait that is destroyed leaves neither a timer nor a waiter behind") {
  for (const bool moving : {false, true}) {
    bench b;
    button_type button(b.pin, b.time);
    {
      auto wait = button.pressed(b.stop.token());
      REQUIRE(!wait.await_ready());
      wait.await_suspend(std::noop_coroutine());
      if (moving) {
        b.pins.drive(4, false);
        b.pins.poll();
      }
      CHECK_EQ(b.time.armed_timers(), moving ? 1u : 0u);
      auto second = button.pressed();
      REQUIRE(second.await_ready());
      CHECK_EQ(second.await_resume().error_or(error::fault), error::busy);
    }
    CHECK_EQ(b.time.armed_timers(), 0u);
    {
      auto next = button.pressed();
      CHECK(!next.await_ready()); // the pin is free
    }
    b.stop.request_cancel(); // calls nobody
    b.pins.poll();
  }
}

TEST_CASE("button: an edge at the end of the rest begins it anew") {
  {
    bench b;
    button_type button(b.pin, b.time);
    b.at(100, false); // two touches of 1 ms, 20 ms apart
    b.at(101, true);
    b.at(121, false);
    b.at(122, true);
    b.stop_at(500);
    CHECK(b.run(presses(b, button)).presses.empty());
  }
  {
    bench b;
    button_type button(b.pin, b.time);
    b.at(100, false); // held to the end, but for two gaps of 1 ms
    b.at(200, true);
    b.at(201, false);
    b.at(221, true);
    b.at(222, false);
    b.stop_at(900);
    REQUIRE(b.run(one_press(button)).has_value());
    CHECK_EQ(b.run(up_at(b, button)), -static_cast<int>(error::canceled));
    CHECK_EQ(b.now_ms(), 900);
  }
}

TEST_CASE("button: a level whose edge the driver has not delivered yet is no rest") {
  bench b;
  button_type button(b.pin, b.time);
  b.at(100, false);
  REQUIRE(b.run(one_press(button)).has_value());
  CHECK(!button.pressed().await_ready());  // a press that lasts is given once
  CHECK(!button.released().await_ready()); // it is down
  b.pins.drive(4, true);                   // and up, 0 ms ago
  CHECK(!button.released().await_ready());
  CHECK_EQ(b.run(up_at(b, button)), 140);
  CHECK(button.released().await_ready());
}

namespace {
// Time that a test sets, for a program that held the core meanwhile.
struct hand_clock {
  time::instant at{};
  [[nodiscard]] time::instant now() const noexcept { return at; }
};
// A pin behind a link, as RP1's: one that dropped reads as high and raises no interrupt, and the
// poll that finds it ends the waits.
struct linked_pin {
  gpio::edge_latch latch;
  bool gone = false;
  [[nodiscard]] bool read() noexcept { return gone; }
  gpio::result<void> arm(gpio::edge edges) noexcept {
    latch.arm(edges);
    return {};
  }
  void disarm() noexcept { latch.disarm(); }
  gpio::edge_awaiter wait_edge(io::cancel_token stop = {}) noexcept { return {latch, stop}; }
  bool poll() noexcept {
    if (gone)
      latch.end(error::fault);
    return latch.service();
  }
};
} // namespace

TEST_CASE("button: a program that was away until after a press sees none") {
  hand_clock clock;
  exec::executor time{vtr::time::clock_ref(clock)};
  pins_type pins;
  pin_type pin = *pins.take_input<4>(gpio::pull::up);
  gpio::button button(pin, time);
  const auto turn = [&](int ms) {
    clock.at = time::instant{} + milliseconds(ms);
    time.fire_timers();
    pins.poll();
  };
  auto wait = button.pressed();
  REQUIRE(!wait.await_ready());
  wait.await_suspend(std::noop_coroutine());
  pins.drive(4, false);
  turn(100);
  pins.drive(4, true); // the program is back at 150, and does not know when this was
  turn(150);
  turn(200);
  CHECK_EQ(time.armed_timers(), 0u);
  CHECK(button.released().await_ready()); // `busy`, for the press is still waited for
  pins.drive(4, false);
  turn(300);
  turn(320);
  CHECK(!button.released().await_ready());
}

TEST_CASE("button: a pin that is lost in the middle of a bounce is an error and no press") {
  hand_clock clock;
  exec::executor time{vtr::time::clock_ref(clock)};
  linked_pin pin;
  gpio::button button(pin, time, pressed_is::high);
  auto wait = button.pressed();
  REQUIRE(!wait.await_ready());
  wait.await_suspend(std::noop_coroutine());
  pin.latch.deliver(gpio::edge::both);
  CHECK(pin.poll());
  pin.gone = true;
  clock.at = clock.at + milliseconds(20);
  time.fire_timers(); // which is what wakes the program
  CHECK(pin.poll());
  CHECK_EQ(wait.await_resume().error_or(error::canceled), error::fault);
}

TEST_CASE("button: a press that released() came across is given to pressed(), once") {
  bench b;
  button_type button(b.pin, b.time);
  CHECK_EQ(b.run(up_at(b, button)), 0);
  b.at(10, false);
  b.run(elsewhere(b, 50));
  b.stop_at(100);
  CHECK_EQ(b.run(up_at(b, button)), -static_cast<int>(error::canceled));
  b.stop.reset();
  b.stop_at(300);
  const log seen = b.run(presses(b, button));
  CHECK(seen.presses == std::vector<int>({150})); // it is still down
  CHECK_EQ(b.now_ms(), 450);
}

TEST_CASE("button: a press that released() came across is given to pressed(), once, after a gap") {
  bench b;
  button_type button(b.pin, b.time);
  CHECK_EQ(b.run(up_at(b, button)), 0);
  b.at(10, false);
  b.at(60, true); // the contacts slip for 1 ms
  b.at(61, false);
  b.run(elsewhere(b, 5));
  b.stop_at(100);
  b.at(10, false);
  b.run(elsewhere(b, 6)); // down, and released() asked at once
  CHECK_EQ(b.run(up_at(b, button)), -static_cast<int>(error::canceled));
  b.stop.reset();
  b.stop_at(100);
  CHECK(b.run(presses(b, button)).presses == std::vector<int>({105}));
}

TEST_CASE("button: a stop that came before the call ends it at once") {
  bench b;
  button_type button(b.pin, b.time);
  b.stop.request_cancel();
  CHECK_EQ(b.run(up_at(b, button)), -static_cast<int>(error::canceled)); // though it is up
  auto wait = button.pressed(b.stop.token());
  REQUIRE(wait.await_ready());
  CHECK_EQ(wait.await_resume().error_or(error::fault), error::canceled);
}

TEST_CASE("button: released() waits for the end of a bounce that nobody waited for") {
  bench b;
  button_type button(b.pin, b.time);
  CHECK_EQ(b.run(up_at(b, button)), 0);
  b.at(10, false);
  b.at(11, true); // up at the call, and down again 1 ms later
  b.at(13, false);
  b.at(100, true);
  b.run(elsewhere(b, 12));
  CHECK_EQ(b.run(up_at(b, button)), 120);
}

TEST_CASE("button: after its pin was switched off the next call switches it on again") {
  bench b;
  button_type button(b.pin, b.time);
  b.world.after(milliseconds(50), [&b] { b.pin.disarm(); });
  CHECK_EQ(b.run(one_press(button)).error_or(error::fault), error::disarmed);
  b.at(50, false);
  REQUIRE(b.run(one_press(button)).has_value());
  CHECK_EQ(b.now_ms(), 120);
  b.pin.disarm(); // while nobody waits
  CHECK_EQ(b.run(one_press(button)).error_or(error::fault), error::disarmed);
  b.at(100, true);
  b.at(200, false);
  REQUIRE(b.run(one_press(button)).has_value());
  CHECK_EQ(b.now_ms(), 340);

  b.at(10, true); // off in the middle of a bounce: how the pin is at the next call counts
  b.stop_at(15);
  CHECK_EQ(b.run(up_at(b, button)), -static_cast<int>(error::canceled));
  b.stop.reset();
  b.pin.disarm();
  CHECK_EQ(b.run(up_at(b, button)), -static_cast<int>(error::disarmed));
  CHECK_EQ(b.run(up_at(b, button)), 355);
}

TEST_CASE("button: a pin that is switched off as the rest ends is no press") {
  bench b;
  button_type button(b.pin, b.time);
  b.at(100, false);
  b.world.after(milliseconds(120), [&b] { b.pin.disarm(); });
  CHECK_EQ(b.run(one_press(button)).error_or(error::fault), error::disarmed);
}

TEST_CASE("button: a stop that is taken back before the driver's poll still ends the wait") {
  bench b;
  button_type button(b.pin, b.time);
  auto wait = button.pressed(b.stop.token());
  REQUIRE(!wait.await_ready());
  wait.await_suspend(std::noop_coroutine());
  b.pins.drive(4, false);
  b.pins.poll();
  b.stop.request_cancel();
  b.stop.reset();
  CHECK(b.pins.poll());
  CHECK_EQ(wait.await_resume().error_or(error::fault), error::canceled);
}

TEST_CASE("button: random contacts give the presses that a plain count of rests gives") {
  std::size_t all = 0, at_the_end = 0;
  for (std::uint32_t seed = 1; seed <= 300; ++seed) {
    std::uint32_t state = seed * 2'654'435'761u;
    const auto draw = [&state](std::uint32_t below) {
      state ^= state << 13;
      state ^= state >> 17;
      state ^= state << 5;
      return static_cast<int>(state % below);
    };
    bench b;
    button_type button(b.pin, b.time);
    // The plain way: an edge that no other follows within 20 ms, nor at their end, is a rest.
    std::vector<int> expected;
    bool level = true, rested_down = false;
    int at = 10;
    for (int edges = 0; edges < 40; ++edges) {
      level = !level;
      b.at(at, level);
      const int gap = draw(3) == 0 ? 20 + draw(3) - 1 : 1 + draw(40);
      at_the_end += gap == 20 ? 1 : 0;
      if (gap > 20) {
        if (!level && !rested_down)
          expected.push_back(at + 20);
        rested_down = !level;
      }
      at += gap;
    }
    b.stop_at(at);
    const log seen = b.run(presses(b, button));
    CHECK(seen.presses == expected);
    all += expected.size();
  }
  CHECK(all > 500);
  CHECK(at_the_end > 500);
}

TEST_CASE("button: a wait for a press that nobody will make panics in a simulation") {
  const auto call = [] {
    bench b;
    button_type button(b.pin, b.time);
    (void)exec::run(b.time, one_press(button), b.pins);
  };
  const auto [died, text] = testing::panics_with(call);
  CHECK(died);
  CHECK(text.contains("nothing is due in any of its simulated sources"));
}

TEST_CASE("button: an edge that no poll has delivered yet is due") {
  bench b;
  CHECK(b.pins.next_due() == time::instant::max());
  REQUIRE(b.pin.arm(gpio::edge::both).has_value());
  b.pins.drive(4, false);
  CHECK(b.pins.next_due() == time::instant{});
  b.pins.lose_interrupts = true;
  CHECK(b.pins.next_due() == time::instant::max());
  b.pins.lose_interrupts = false;
  b.pins.poll();
  CHECK(b.pins.next_due() == time::instant::max());
}

TEST_CASE("button: another task that waits already is `busy`") {
  bench b;
  button_type button(b.pin, b.time);
  start_detached(abandoned(button));
  CHECK_EQ(b.run(one_press(button)).error_or(error::fault), error::busy);
  b.pin.disarm(); // ends the first one
  b.pins.poll();
}
