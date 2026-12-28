// usb::sockets and usb::stick over the simulated controller, which has one root port: the contract
// (vtr/usb/testing/sockets.hpp), a hub of USB 3, one hub too many, a port that somebody else has
// enabled, and the words for a socket and a device.
#include <algorithm>
#include <array>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vtr/allocators/testing/refused_frames.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/sockets.hpp>
#include <vtr/usb/stick.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>
#include <vtr/usb/testing/sockets.hpp>

using namespace vtr;
using usb::testing::hub_model;
using usb::testing::detail::socket_event;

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
  fixed_buffer_pool<2048, 8> pool;

  host& controller() { return hc; }
  void plug(int, usb::testing::function& f) {
    f.bus_reset();
    hc.attach(&f);
  }
  void unplug(int) { hc.detach(); }
  bool poll() { return hc.poll(); }
  void halt() {
    hc.on = false;
    hc.detach();
    hc.shutdown();
  }
  lease buffer() { return pool.try_acquire(); }
};
using socket_case = usb::testing::detail::socket_case<bed>;

} // namespace

TEST_CASE("usb sockets: the contract") {
  CHECK_EQ(usb::testing::sockets_contract<refused_frames::emptied_pool>(
               [] { return std::make_unique<bed>(); }),
           std::string());
}

// The coroutine frames that are held now.
std::uint64_t frames_held() {
  const auto s = alloc::default_pool::stats();
  return s.allocations + s.large - s.frees - s.large_frees;
}

TEST_CASE("usb sockets: a hub that waits holds four frames, at most five while it is asked, and "
          "none once it is pulled out") {
  bed b;
  socket_case x(b);
  x.start();
  x.go(1000);
  const std::uint64_t idle = frames_held();
  b.plug(0, x.hub);
  x.go(2000);
  REQUIRE(x.usb.hubs() == 1);
  // Its task and that one's starter, the watcher's run() and watch(), and read_changes() while
  // the hub is asked, which Clang puts into watch()'s frame. The simulated hub answers at once;
  // the watch then waits a period.
  std::uint64_t least = ~std::uint64_t{0}, most = 0;
  x.go(time::milliseconds(2000), [&] {
    least = std::min(least, frames_held() - idle);
    most = std::max(most, frames_held() - idle);
  });
  CHECK_EQ(least, 4u);
  CHECK(most <= 5u);
  b.unplug(0);
  x.go(1000);
  CHECK_EQ(x.usb.hubs(), 0u);
  CHECK_EQ(frames_held(), idle);
}

TEST_CASE("usb sockets: a hub of USB 3 is told as unsupported") {
  bed b;
  socket_case x(b);
  x.hub.speed = usb::speed::super;
  x.hub.max_packet0 = 512;
  x.hub.device_descriptor[3] = std::byte{3};
  x.hub.device_descriptor[7] = std::byte{9};
  x.start();
  b.plug(0, x.hub);
  x.go(2000);
  REQUIRE(x.events.size() == 2);
  CHECK(x.events[0].what == socket_event::came);
  CHECK(x.events[1].what == socket_event::failed);
  CHECK(x.events[1].why == io::error::unsupported);
  CHECK_EQ(x.usb.hubs(), 0u);
  b.unplug(0);
  x.go(1000);
  CHECK(x.is(x.in(), socket_event::left));
}

TEST_CASE("usb sockets: the sixth hub in a row is told as unsupported") {
  bed b;
  std::array<hub_model, 6> hubs{hub_model(4), hub_model(4), hub_model(4),
                                hub_model(4), hub_model(4), hub_model(4)};
  usb::testing::keyboard_model keys;
  hubs[4].plug(2, &keys);
  socket_case x(b);
  for (std::size_t i = 0; i + 1 < hubs.size(); ++i)
    hubs[i].plug(1, &hubs[i + 1]);
  x.start();
  b.plug(0, hubs[0]);
  x.go(8000);
  const usb::socket last{{1, 1, 1, 1, 1, 1}};
  CHECK(x.is(last, socket_event::failed));
  CHECK(x.last(last)->why == io::error::unsupported);
  CHECK_EQ(x.usb.hubs(), 5u);
  const usb::socket beside{{1, 1, 1, 1, 1, 2}};
  REQUIRE(x.is(beside, socket_event::came));
  CHECK_EQ(x.last(beside)->name, std::string("a keyboard"));
}

TEST_CASE("usb sockets: a port that somebody else has enabled panics, and so does a second life") {
  const auto [died, words] = testing::panics_with([] {
    bed b;
    socket_case x(b);
    b.plug(0, x.nets[0]);
    b.hc.set_port_reset(true);
    b.hc.set_port_reset(false);
    x.start();
  });
  CHECK(died);
  CHECK(std::string_view(words).find("somebody else") != std::string_view::npos);
  const auto [again, reason] = testing::panics_with([] {
    bed b;
    socket_case x(b);
    x.start();
    x.stop.request_cancel();
    x.go(500);
    if (x.run_hook.done)
      x.start();
  });
  CHECK(again);
  CHECK(std::string_view(reason).find("after a stop") != std::string_view::npos);
}

namespace {

// A taker with work of its own, which ends after `works`, or with the sockets if that is 0.
template <bool Asks>
struct worker {
  static constexpr bool runs_in_sockets = Asks;
  exec::executor* timers;
  time::duration works{};
  bool fails = false;
  int began = 0, ended = 0;
  bool connected(usb::socket, const usb::device&, std::span<const std::byte>) { return false; }
  task<void> disconnected(usb::socket) { co_return; }
  task<void> run(io::cancel_token stop) {
    ++began;
    co_await io::pause_until(*timers, timers->now() + (works.ns != 0 ? works : time::seconds(99)),
                             stop);
    ++ended;
    if (fails)
      vtr::raise<vtr::io_failure>(io::error::io_failure);
  }
};

// The sockets with the takers beside a stop after 5 seconds: how long they ran, and what they
// threw, in milliseconds and words.
struct outcome {
  std::int64_t ms = 0;
  std::string threw;
};
template <class... Takers>
task<void> serve(bed& on, outcome& out, Takers&... each) {
  usb::sockets sockets(on.hc, on.ex, on.pool, each...);
  io::cancel_source stop;
  const exec::executor::deadline end(on.ex, stop, on.ex.now() + time::seconds(5));
  const time::instant from = on.ex.now();
  try {
    co_await sockets.run(stop.token());
  } catch (const vtr::io_failure& e) {
    out.threw = e.what();
  }
  out.ms = (on.ex.now() - from).ns / 1'000'000;
}
template <class... Takers>
outcome run_with(bed& b, Takers&... takers) {
  outcome seen;
  exec::run(b.ex, serve(b, seen, takers...), b.world, b.hc);
  return seen;
}

} // namespace

TEST_CASE("usb sockets: a taker that asks for it is run beside the sockets, and one that does not "
          "is not") {
  bed b;
  worker<true> first{&b.ex}, second{&b.ex};
  worker<false> silent{&b.ex};
  const outcome seen = run_with(b, first, silent, second);
  CHECK_EQ(seen.threw, "");
  CHECK_EQ(seen.ms, 5000);
  for (const auto* one : {&first, &second}) {
    CHECK_EQ(one->began, 1);
    CHECK_EQ(one->ended, 1); // by the sockets' stop, and before their run() returned
  }
  CHECK_EQ(silent.began, 0);
}

TEST_CASE("usb sockets: they go on without a taker whose work has ended, and end with one whose "
          "work has failed") {
  bed b;
  worker<true> done{&b.ex, time::seconds(1)};
  const outcome without = run_with(b, done);
  CHECK_EQ(done.ended, 1);
  CHECK_EQ(without.threw, "");
  CHECK_EQ(without.ms, 5000);
  worker<true> broken{&b.ex, time::seconds(1), true}, other{&b.ex};
  const outcome with = run_with(b, other, broken);
  CHECK(!with.threw.empty());
  CHECK(with.ms >= 1000);
  CHECK(with.ms < 1200);
  CHECK_EQ(other.ended, 1);
}

TEST_CASE("usb sockets: it runs again once the controller has stopped and started") {
  bed b;
  socket_case x(b);
  x.hub.plug(1, &x.nets[0]);
  x.start();
  b.plug(0, x.hub);
  x.go(1500);
  b.halt();
  x.go(3000);
  REQUIRE(x.run_hook.done);
  b.hc.on = true;
  x.start();
  b.plug(0, x.hub);
  x.go(1500);
  CHECK_EQ(x.count(socket_event::came, x.in(1)), 2u);
}

TEST_CASE("usb stick: an exchange during a write fails one flush, and no other") {
  struct work {
    static task<void> write(socket_case& x, std::string& log) {
      for (const bool flushes : {false, true, true}) {
        try {
          if (flushes) {
            (void)co_await x.disk.flush();
          } else {
            auto data = x.bed->buffer();
            data.append(512);
            (void)co_await x.disk.write_blocks(7, std::move(data));
          }
          log += "ok ";
        } catch (const vtr::io_failure& e) {
          log += e.code() == io::error::io_failure ? "lost " : "gone ";
        }
      }
    }
  };
  bed b;
  socket_case x(b);
  x.hub.plug(1, &x.one);
  x.start();
  b.plug(0, x.hub);
  x.go(1500);
  CHECK(usb::testing::detail::find_now(x).has_value());
  std::string log;
  socket_case::ended hook;
  const auto one = [](socket_case& on, std::string&) -> task<void> {
    auto data = on.bed->buffer();
    data.append(512);
    (void)co_await on.disk.write_blocks(3, std::move(data));
  };
  x.beside(one(x, log), hook);
  x.go(100);
  REQUIRE(hook.done);
  x.hub.unplug(1);
  x.go(600);
  x.hub.plug(1, &x.two);
  x.go(600);
  CHECK(usb::testing::detail::find_now(x).has_value());
  x.beside(work::write(x, log), hook);
  x.go(1500); // one that fails waits for gone_limit
  CHECK_EQ(log, std::string("ok lost ok "));
  CHECK(x.two.disk.contains(7));
}

// One read of the stick that fails: its first `failing` transfers do, or the stick was `pulled` out
// and the hub has not said so yet.
struct failed_read {
  std::optional<io::error> end;
  std::int64_t ms = 0; // how long it took

  static task<void> read(socket_case& x, failed_read& out) {
    const time::instant begin = x.bed->ex.now();
    try {
      const auto got = co_await x.disk.read_blocks(0, 1, x.bed->buffer());
      CHECK(!got.status);
    } catch (const vtr::io_failure& e) {
      out.end = e.code();
    }
    out.ms = (x.bed->ex.now() - begin).ns / 1'000'000;
  }
  failed_read(unsigned failing, bool pulled) {
    bed b;
    socket_case x(b);
    x.hub.plug(1, &x.one);
    x.start();
    b.plug(0, x.hub);
    x.go(1500);
    CHECK(usb::testing::detail::find_now(x).has_value());
    socket_case::ended hook;
    b.hc.fail_next = failing;
    if (pulled)
      x.hub.unplug(1);
    x.beside(read(x, *this), hook);
    x.go(1000);
    CHECK(hook.done);
  }
};

TEST_CASE("usb stick: destroying a stick panics while a request of it runs") {
  bed b;
  socket_case x(b);
  x.hub.plug(1, &x.one);
  x.start();
  b.plug(0, x.hub);
  x.go(1500);
  CHECK(usb::testing::detail::find_now(x).has_value());
  const auto [aborted, text] = testing::panics_with([&] {
    const auto read = [](socket_case& of) -> task<void> {
      (void)co_await of.disk.read_blocks(0, 1, of.bed->buffer());
    };
    auto reading = read(x);
    reading.handle().resume();
    std::destroy_at(&x.disk);
    std::_Exit(0);
  });
  CHECK(aborted);
  CHECK(text.contains("usb: a stick was destroyed while a request ran"));
}

TEST_CASE("usb stick: a request that failed just before the pull was seen says not_connected") {
  const failed_read pulled(0, true);
  CHECK(pulled.end == io::error::not_connected);
  CHECK(pulled.ms < 740);
}

TEST_CASE("usb stick: a request that fails while the stick is there says so at once") {
  const failed_read stays(1, false);
  CHECK(stays.end == io::error::io_failure);
  CHECK(stays.ms < 20);
  // Asked whether it is there, it does not answer either.
  const failed_read mute(2, false);
  CHECK(mute.end == io::error::io_failure);
  CHECK(mute.ms >= 740);
}

TEST_CASE("usb stick: medium_sign() is 0 without a stick, and another for each that comes") {
  bed b;
  socket_case x(b);
  CHECK(x.disk.medium_sign() == 0u);
  x.hub.plug(1, &x.one);
  x.start();
  b.plug(0, x.hub);
  x.go(1500);
  const auto first = x.disk.medium_sign();
  CHECK(first.value_or(0) != 0);
  CHECK(usb::testing::detail::find_now(x).has_value());
  CHECK(x.disk.medium_sign() == first); // finding it changes nothing
  x.hub.unplug(1);
  x.go(600);
  CHECK(x.disk.medium_sign() == 0u);
  x.hub.plug(1, &x.one); // the same one
  x.go(600);
  CHECK(x.disk.medium_sign().value_or(0) != 0);
  CHECK(x.disk.medium_sign() != first);
  x.disk.give_up();
  CHECK(x.disk.medium_sign() == 0u);
}

TEST_CASE("usb socket: a way in words, to the longest there is") {
  const usb::socket at = usb::socket{{3}}.behind(1);
  CHECK_EQ(std::string(usb::text(at).c_str()), std::string("socket 1 of the hub in socket 3"));
  CHECK_EQ(at.depth(), 2u);
  CHECK(at == (usb::socket{{3, 1}}));
  const usb::socket longest{{255, 255, 255, 255, 255, 255}};
  CHECK_EQ(longest.depth(), usb::most_sockets);
  const std::string words = usb::text(longest).c_str();
  CHECK_EQ(words.size(), 135u);
  CHECK(words.ends_with("of the hub in socket 255"));
  CHECK_EQ(std::string(usb::text(usb::socket{{10}}).c_str()), std::string("socket 10"));
  CHECK_EQ(std::string(usb::text(usb::socket{{105}}).c_str()), std::string("socket 105"));
}

TEST_CASE("usb socket: a device has the name of what it is for") {
  const auto name = [](std::uint8_t of, std::uint8_t subclass, std::uint8_t protocol,
                       std::uint8_t second = 0, std::uint8_t second_protocol = 0) {
    usb::testing::bytes c;
    usb::testing::put(c, {9, 2, 27, 0, 2, 1, 0, 0x80, 50});
    usb::testing::put(c, {9, 4, 0, 0, 0, of, subclass, protocol, 0});
    usb::testing::put(c, {9, 4, 1, 0, 0, second, 0, second_protocol, 0});
    return std::string(usb::name_of(usb::device{}, c));
  };
  CHECK_EQ(name(1, 1, 0), std::string("a sound device"));
  CHECK_EQ(name(2, 2, 1), std::string("a serial port"));
  CHECK_EQ(name(2, 6, 0), std::string("a network adapter"));
  CHECK_EQ(name(3, 1, 1), std::string("a keyboard"));
  CHECK_EQ(name(3, 1, 2), std::string("a mouse"));
  CHECK_EQ(name(3, 0, 0), std::string("an input device"));
  CHECK_EQ(name(6, 1, 1), std::string("a camera"));
  CHECK_EQ(name(7, 1, 2), std::string("a printer"));
  CHECK_EQ(name(8, 6, 0x50), std::string("a USB stick or disk"));
  CHECK_EQ(name(9, 0, 0), std::string("a hub"));
  CHECK_EQ(name(0x0e, 1, 0), std::string("a camera"));
  CHECK_EQ(name(0xe0, 1, 1), std::string("a radio adapter"));
  CHECK_EQ(name(0xff, 0, 0), std::string("a device"));
  CHECK_EQ(name(8, 6, 0x50, 3, 1), std::string("a keyboard")); // its storage came first
  CHECK_EQ(name(0xff, 0, 0, 7), std::string("a printer"));
  usb::device hub;
  hub.descriptor.device_class = 9;
  CHECK_EQ(std::string(usb::name_of(hub, {})), std::string("a hub"));
}
