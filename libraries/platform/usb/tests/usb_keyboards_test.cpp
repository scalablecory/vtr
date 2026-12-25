// usb::keyboards over the simulated controller, behind a hub: keys of several keyboards with their
// sockets, one that is pulled out in the middle and comes back, a queue that is full, a wait that
// is canceled, a second one, keyboards that refuse a request or find no memory, a controller that
// stops, and the end of a program while keys are typed.
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <vtr/allocators/testing/refused_frames.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/keyboards.hpp>
#include <vtr/usb/sockets.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>

using namespace vtr;
using usb::testing::hub_model;
using usb::testing::keyboard_model;

namespace {

using time::milliseconds;
using time::seconds;

// The simulated controller, which can stop.
struct host : usb::testing::sim_host {
  bool on = true;
  [[nodiscard]] bool ready() const noexcept { return on; }
};
using keyboards_type = usb::keyboards<host, exec::executor>;

constexpr std::uint8_t key_a = 0x04, left_shift = 0x02;

// A hub with two keyboards, and a program's loop.
struct bench {
  bench() {
    hub.plug(1, &first);
    hub.plug(3, &second);
    port.attach(&hub);
  }
  sim::world world{};
  sim::virtual_clock clock{world};
  exec::executor time{time::clock_ref(clock)};
  host port;
  hub_model hub{4};
  keyboard_model first, second;
  fixed_buffer_pool<2048, 8> buffers{};
  keyboards_type keys{port, time, buffers};
  io::cancel_source stop{};
  bool watching = false;

  // Runs `work` beside usb::sockets, and then ends everything.
  void run(task<void> work) {
    exec::run(time, beside(std::move(work)), world, port);
    CHECK_EQ(keys.count(), 0u);
    CHECK_EQ(buffers.available(), 8u);
    port.shutdown();
  }
  task<void> watch() {
    watching = true;
    usb::sockets sockets(port, time, buffers, keys);
    co_await sockets.run(stop.token());
    watching = false;
  }
  task<void> beside(task<void> work) {
    start_detached(watch());
    co_await sleep(seconds(2));
    co_await std::move(work);
    stop.request_cancel();
    while (watching)
      co_await sleep(milliseconds(10));
    co_await keys.close();
  }
  task<void> sleep(time::duration t) { co_await io::pause_until(time, time.now() + t, {}); }
};

// What a wait for a key gave.
task<void> wait_for(keyboards_type& keys, io::cancel_token stop,
                    std::optional<io::result<usb::key>>& out) {
  out = co_await keys.pressed(stop);
}

const usb::socket at_first{{1, 1}}, at_second{{1, 3}};

} // namespace

TEST_CASE("usb keyboards: the keys of two keyboards come in order, each with its socket") {
  bench desk;
  desk.run([](bench& on) -> task<void> {
    CHECK_EQ(on.keys.count(), 2u);
    std::optional<io::result<usb::key>> got;
    start_detached(wait_for(on.keys, {}, got));
    co_await on.sleep(seconds(5));
    CHECK(!got);
    on.first.type(key_a);
    co_await on.sleep(milliseconds(50));
    REQUIRE(got.has_value());
    REQUIRE(got->has_value());
    CHECK_EQ((*got)->ascii, 'a');
    CHECK_EQ((*got)->usage, key_a);
    CHECK((*got)->at == at_first);
    CHECK_EQ(on.keys.waiting(), 0u); // its release is no key
    on.second.press(left_shift, {});
    on.second.press(left_shift, {key_a});
    on.second.press(0, {});
    co_await on.sleep(milliseconds(100));
    on.first.type(key_a + 1);
    co_await on.sleep(milliseconds(100));
    CHECK_EQ(on.keys.waiting(), 3u);
    const auto shift = co_await on.keys.pressed();
    REQUIRE(shift.has_value());
    CHECK_EQ(shift->ascii, '\0');
    CHECK_EQ(shift->modifiers, left_shift);
    const auto big = co_await on.keys.pressed();
    REQUIRE(big.has_value());
    CHECK_EQ(big->ascii, 'A');
    CHECK(big->at == at_second);
    const auto last = co_await on.keys.pressed();
    REQUIRE(last.has_value());
    CHECK_EQ(last->ascii, 'b');
    CHECK(last->at == at_first);
    CHECK_EQ(on.keys.stats().keys, 4u);
    CHECK_EQ(on.keys.stats().dropped, 0u);
  }(desk));
}

TEST_CASE("usb keyboards: one that is pulled out loses nothing that was typed, and comes back") {
  bench b;
  b.run([](bench& on) -> task<void> {
    for (int round = 0; round < 12; ++round) { // more often than there are buffers
      on.first.press(0, {key_a});              // held when it goes
      co_await on.sleep(milliseconds(100));
      on.hub.unplug(1);
      co_await on.sleep(seconds(1));
      CHECK_EQ(on.keys.count(), 1u);
      const auto kept = co_await on.keys.pressed();
      REQUIRE(kept.has_value());
      CHECK(kept->at == at_first);
      CHECK_EQ(on.keys.waiting(), 0u);
      on.second.type(key_a);
      const auto other = co_await on.keys.pressed();
      REQUIRE(other.has_value());
      CHECK(other->at == at_second);
      on.first.reports.clear();
      on.hub.plug(1, &on.first);
      co_await on.sleep(seconds(1));
      CHECK_EQ(on.keys.count(), 2u);
    }
  }(b));
}

TEST_CASE("usb keyboards: a full queue keeps the oldest keys and counts the others") {
  bench b;
  b.run([](bench& on) -> task<void> {
    constexpr std::size_t more = 9;
    for (std::size_t i = 0; i < keyboards_type::room + more; ++i)
      on.first.type(static_cast<std::uint8_t>(key_a + i % 26));
    co_await on.sleep(seconds(60));
    CHECK(on.first.reports.empty());
    CHECK_EQ(on.keys.waiting(), keyboards_type::room);
    CHECK_EQ(on.keys.stats().dropped, more);
    CHECK_EQ(on.keys.stats().keys, keyboards_type::room + more);
    for (std::size_t i = 0; i < keyboards_type::room; ++i) {
      const auto one = co_await on.keys.pressed();
      REQUIRE(one.has_value());
      CHECK_EQ(one->ascii, static_cast<char>('a' + i % 26));
    }
    CHECK_EQ(on.keys.waiting(), 0u);
    on.second.type(key_a + 25); // the queue goes round
    const auto after = co_await on.keys.pressed();
    REQUIRE(after.has_value());
    CHECK_EQ(after->ascii, 'z');
    CHECK(after->at == at_second);
  }(b));
}

TEST_CASE("usb keyboards: a wait is canceled at once, there is one at a time, and keys stay") {
  bench b;
  b.run([](bench& on) -> task<void> {
    io::cancel_source stop;
    std::optional<io::result<usb::key>> waits;
    start_detached(wait_for(on.keys, stop.token(), waits));
    co_await on.sleep(milliseconds(10));
    const auto second = co_await on.keys.pressed();
    REQUIRE(!second);
    CHECK(second.error() == io::error::no_buffer_space);
    CHECK(!waits);
    stop.request_cancel();
    co_await on.sleep(milliseconds(1));
    REQUIRE(waits.has_value());
    REQUIRE(!*waits);
    CHECK(waits->error() == io::error::canceled);
    on.first.type(key_a);
    co_await on.sleep(milliseconds(100));
    const auto kept = co_await on.keys.pressed(stop.token()); // a key that waits is given
    REQUIRE(kept.has_value());
    CHECK_EQ(kept->ascii, 'a');
    const auto ended = co_await on.keys.pressed(stop.token());
    REQUIRE(!ended);
    CHECK(ended.error() == io::error::canceled);
  }(b));
}

TEST_CASE("usb keyboards: one that refuses the boot protocol is asked again once a second") {
  bench b;
  b.first.refuse_protocol = true;
  b.run([](bench& on) -> task<void> {
    const std::uint64_t before = on.keys.stats().retries;
    co_await on.sleep(seconds(10));
    CHECK(on.keys.stats().retries >= before + 9);
    CHECK(on.keys.stats().retries <= before + 11);
    on.second.type(key_a); // the other works meanwhile
    const auto other = co_await on.keys.pressed();
    REQUIRE(other.has_value());
    CHECK(other->at == at_second);
    on.first.refuse_protocol = false;
    co_await on.sleep(seconds(2));
    on.first.type(key_a);
    const auto now = co_await on.keys.pressed();
    REQUIRE(now.has_value());
    CHECK(now->at == at_first);
  }(b));
}

TEST_CASE("usb keyboards: without a buffer one asks for it once a second") {
  bench b;
  std::vector<lease> taken;
  while (b.buffers.available() != 0)
    taken.push_back(b.buffers.try_acquire());
  exec::run(
      b.time,
      [](bench& on) -> task<void> {
        CHECK(on.keys.connected(at_first, {}, on.first.configurations[0]));
        co_await on.sleep(milliseconds(3500));
        CHECK_EQ(on.keys.stats().retries, 4u);
        CHECK_EQ(on.keys.count(), 1u);
        co_await on.keys.close();
        CHECK_EQ(on.keys.count(), 0u);
      }(b),
      b.world, b.port);
  b.port.shutdown();
}

TEST_CASE("usb keyboards: without memory for its task one is offered again") {
  bench b;
  const usb::device found{};
  const auto& configuration = b.first.configurations[0];
  {
    const refused_frames::emptied_pool none;
    CHECK(!b.keys.connected(at_first, found, configuration));
  }
  CHECK_EQ(b.keys.count(), 0u);
  CHECK_EQ(b.keys.stats().retries, 1u);
  CHECK(b.keys.wish() == usb::wish::offers);
  CHECK(b.keys.wish() == usb::wish::none); // once
  b.port.shutdown();
}

TEST_CASE("usb keyboards: what is no keyboard is left to others") {
  bench b;
  auto mouse = b.first.configurations[0];
  mouse[16] = std::byte{2}; // its interface's protocol
  CHECK(!b.keys.connected(at_first, {}, mouse));
  CHECK(b.keys.wish() == usb::wish::none);
  b.port.shutdown();
}

TEST_CASE("usb keyboards: a controller that stops ends them, and a wait goes on") {
  bench b;
  b.run([](bench& on) -> task<void> {
    std::optional<io::result<usb::key>> waits;
    io::cancel_source stop;
    start_detached(wait_for(on.keys, stop.token(), waits));
    co_await on.sleep(milliseconds(100));
    on.port.on = false;
    on.port.detach();
    on.port.shutdown();
    while (on.watching)
      co_await on.sleep(milliseconds(10));
    CHECK_EQ(on.keys.count(), 0u);
    CHECK(!waits);
    stop.request_cancel();
    co_await on.sleep(milliseconds(1));
    CHECK(waits.has_value());
  }(b));
}
