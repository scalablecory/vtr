// serial::port's write() and ask(), over a simulated UART that sends at the wire's speed: that a
// text is out when a write ends, whole and in its turn, and each other way in which one can end.
#include <algorithm>
#include <array>
#include <coroutine>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/serial/port.hpp>
#include <vtr/serial/testing/contract.hpp>
#include <vtr/serial/testing/sim_receiver.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

namespace serial = vtr::serial;
using vtr::task;
using vtr::time::duration;
using vtr::time::instant;
using vtr::time::milliseconds;
using vtr::time::seconds;

namespace {

// How a write ended.
enum class end : std::uint8_t { whole, canceled, stands_still, closed, other };

struct bench {
  vtr::sim::world world{};
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  serial::testing::sim_receiver wire{};
  serial::port<serial::testing::sim_receiver&> port{time, wire};

  explicit bench(std::uint32_t baud = 9600, std::size_t depth = 16) {
    wire.rate = baud;
    wire.depth = depth;
    wire.sends_in_time(world);
    port.start();
  }
  ~bench() { port.stop(); }
  void run(task<void> work) { vtr::exec::run(time, std::move(work), world, port); }
  [[nodiscard]] duration characters(std::int64_t count) const {
    return serial::testing::character_time(wire.rate) * count;
  }
  task<void> sleep(duration time_long) { (void)co_await time.sleep_for(time_long); }
  // As a program that paints: the world goes on, and nobody looks at the port. One wait() of the
  // world goes to its next event only.
  void holds_the_loop(duration time_long) {
    for (const instant until = world.now() + time_long; world.now() < until;)
      world.wait(until);
  }

  task<end> write(std::string_view text, vtr::io::cancel_token stop = {}) {
    try {
      const bool all = co_await port.write(time, text, stop);
      co_return all ? end::whole : end::canceled;
    } catch (const vtr::io_failure& why) {
      if (why.is(serial::write_error::stands_still) && why.code() == vtr::errc::timed_out)
        co_return end::stands_still;
    } catch (const vtr::state_conflict& why) {
      if (why.code() == vtr::errc::closed)
        co_return end::closed;
    }
    co_return end::other;
  }
  // The same as a task of its own, whose end is noted.
  task<void> note(std::string_view text, std::vector<end>& ends, vtr::io::cancel_token stop = {}) {
    const end how = co_await write(text, stop);
    ends.push_back(how);
  }
};

// A coroutine that runs at once, and that the test destroys while it waits.
struct abandoned {
  struct promise_type : vtr::async_frame {
    abandoned get_return_object() noexcept {
      return {std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    std::suspend_never initial_suspend() noexcept { return {}; }
    std::suspend_always final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    void unhandled_exception() noexcept { std::abort(); }
  };
  std::coroutine_handle<promise_type> handle;
};
abandoned begin_write(bench& on, std::string_view text) { co_await on.port.write(on.time, text); }

std::string long_text(std::size_t size) {
  std::string text;
  for (std::size_t i = 0; i < size; ++i)
    text += static_cast<char>('a' + i % 26);
  return text;
}

} // namespace

TEST_CASE("serial port write: it ends when the last character has left the pin, and not before") {
  for (const std::size_t depth : {8u, 16u, 64u})
    for (const std::size_t size : {1u, 3u, 8u, 9u, 200u}) {
      bench on(9600, depth);
      const std::string text = long_text(size);
      on.run([](bench& at, std::string_view what) -> task<void> {
        const instant began = at.world.now();
        co_await at.port.write(at.time, what);
        CHECK_EQ(at.wire.heard, what);
        const auto took = at.world.now() - began;
        const auto least = at.characters(static_cast<std::int64_t>(what.size()));
        CHECK(took >= least);
        // Nothing is lost between two looks: the UART does not run empty.
        CHECK(took <= least + at.characters(2));
      }(on, text));
    }
}

TEST_CASE("serial port write: the loop goes on meanwhile, and lines are read") {
  bench on;
  const std::string text = long_text(400); // 417 ms
  unsigned ticks = 0;
  std::string got;
  bool written = false;
  on.run([](bench& at, std::string_view what, unsigned& ticked, std::string& line,
            bool& done) -> task<void> {
    co_await at.sleep(seconds(1));
    at.time.spawn([](bench& of, std::string_view all, bool& ended) -> task<void> {
      co_await of.port.write(of.time, all);
      ended = true;
    }(at, what, done));
    at.wire.sends(at.world, "12.5 kg\r\n");
    std::array<char, 32> room;
    line = co_await at.port.read_line(room);
    CHECK(!done);
    while (!done) {
      co_await at.sleep(milliseconds(1));
      ++ticked;
    }
  }(on, text, ticks, got, written));
  CHECK_EQ(got, "12.5 kg");
  CHECK_EQ(on.port.stats().dropped(), 0u);
  CHECK(ticks > 300);
  CHECK_EQ(on.wire.heard, text);
}

TEST_CASE("serial port write: an empty text is out at once") {
  bench on;
  on.run([](bench& at) -> task<void> {
    const instant began = at.world.now();
    const end how = co_await at.write("");
    CHECK(how == end::whole);
    CHECK(at.world.now() == began);
  }(on));
}

TEST_CASE("serial port write: a UART that stands still is told, also of three characters") {
  for (const std::uint32_t baud : {300u, 9'600u, 115'200u})
    for (const std::size_t size : {3u, 16u, 17u, 300u}) {
      bench on(baud);
      const std::string text = long_text(size);
      on.run([](bench& at, std::string_view what) -> task<void> {
        at.wire.stands_still = true;
        const instant began = at.world.now();
        const end how = co_await at.write(what);
        CHECK(how == end::stands_still);
        // 128 characters of eleven bits and the pause, and no more than one look later.
        const auto bound =
            serial::sending_time(at.wire.rate, 128) + serial::line_pause(at.wire.rate);
        const auto took = at.world.now() - began;
        CHECK(took >= bound);
        CHECK(took.ns <= (bound + serial::sending_time(at.wire.rate, 16)).ns);
      }(on, text));
    }
}

TEST_CASE("serial port write: one that stops in the middle of a text is told, and the next goes") {
  bench on;
  const std::string text = long_text(300);
  on.run([](bench& at, std::string_view what) -> task<void> {
    at.world.after(milliseconds(100), [&at] { at.wire.stands_still = true; });
    const end how = co_await at.write(what);
    CHECK(how == end::stands_still);
    CHECK(at.wire.heard.size() > 50);
    CHECK(what.starts_with(at.wire.heard));
  }(on, text));
  bench again;
  again.run([](bench& at) -> task<void> {
    at.wire.stands_still = true;
    const end first = co_await at.write("one");
    CHECK(first == end::stands_still);
    at.wire.stands_still = false;
    at.wire.goes_on();
    const end second = co_await at.write("two");
    CHECK(second == end::whole);
    CHECK_EQ(at.wire.heard, "onetwo"); // what the UART held was not taken back
  }(again));
}

TEST_CASE("serial port write: a loop that is busy for a second does not make a failure of it") {
  bench on;
  const std::string text = long_text(100);
  on.run([](bench& at, std::string_view what) -> task<void> {
    std::vector<end> ends;
    at.time.spawn(at.note(what, ends));
    co_await at.sleep(milliseconds(3));
    at.holds_the_loop(seconds(1));               // the UART sends on; nobody looks
    CHECK_EQ(at.wire.heard, what.substr(0, 16)); // what it held
    while (ends.empty())
      co_await at.sleep(milliseconds(1));
    CHECK(ends[0] == end::whole);
    CHECK_EQ(at.wire.heard, what);
  }(on, text));
}

TEST_CASE("serial port write: a token ends it at each moment, and the next text is whole") {
  const std::string text = long_text(40); // 42 ms, of which the last 17 in the UART
  bool in_the_middle = false, at_the_end = false;
  for (int after = 0; after < 45; ++after) {
    bench on;
    on.run([](bench& at, std::string_view what, int ms, bool& middle, bool& last) -> task<void> {
      vtr::io::cancel_source stop;
      if (ms == 0)
        stop.request_cancel();
      else
        at.world.after(milliseconds(ms), [&stop] { stop.request_cancel(); });
      const instant began = at.world.now();
      const end how = co_await at.write(what, stop.token());
      if (how == end::canceled)
        CHECK(at.world.now() == began + milliseconds(ms));
      else
        CHECK_EQ(at.wire.heard, what);
      if (ms < 41 || ms > 43) // out after 41.7, and seen a look later
        CHECK(how == (ms < 41 ? end::canceled : end::whole));
      const end next = co_await at.write("|next");
      CHECK(next == end::whole);
      CHECK(at.wire.heard.ends_with("|next"));
      const auto sent = std::string_view(at.wire.heard).substr(0, at.wire.heard.size() - 5);
      CHECK(what.starts_with(sent));
      middle |= sent.size() < what.size();
      last |= how == end::canceled && sent.size() == what.size();
    }(on, text, after, in_the_middle, at_the_end));
  }
  CHECK(in_the_middle);
  CHECK(at_the_end);
}

TEST_CASE("serial port write: a token that was requested before its turn sends nothing") {
  bench on;
  const std::string text = long_text(100);
  on.run([](bench& at, std::string_view what) -> task<void> {
    vtr::io::cancel_source stop;
    stop.request_cancel();
    const end alone = co_await at.write("label", stop.token());
    CHECK(alone == end::canceled);
    co_await at.sleep(milliseconds(50));
    CHECK_EQ(at.wire.heard, "");
    std::vector<end> ends;
    at.time.spawn(at.note(what, ends));
    co_await at.time.yield();
    const end behind = co_await at.write("label", stop.token());
    CHECK(behind == end::canceled);
    co_await at.sleep(milliseconds(150));
    CHECK_EQ(at.wire.heard, what);
  }(on, text));
}

TEST_CASE("serial port write: a stop, and a start behind it, end it with closed") {
  for (const bool starts : {false, true}) {
    bench on;
    const std::string text = long_text(100);
    on.run([](bench& at, std::string_view what, bool again) -> task<void> {
      at.world.after(milliseconds(20), [&at, again] {
        at.port.stop();
        if (again)
          at.port.start(); // which may have emptied the UART
      });
      const end how = co_await at.write(what);
      CHECK(how == end::closed);
      CHECK(at.world.now() <= instant{} + milliseconds(35));
      const end next = co_await at.write("next");
      CHECK(next == (again ? end::whole : end::closed));
    }(on, text, starts));
  }
}

TEST_CASE("serial port write: one that waits for its turn is told of a stop too") {
  bench on;
  const std::string text = long_text(100);
  on.run([](bench& at, std::string_view what) -> task<void> {
    std::vector<end> ends;
    at.time.spawn(at.note(what, ends));
    at.time.spawn(at.note("second", ends));
    co_await at.sleep(milliseconds(20));
    at.port.stop();
    co_await at.sleep(milliseconds(20));
    CHECK((ends == std::vector<end>{end::closed, end::closed}));
    CHECK(at.wire.heard.find("second") == std::string::npos);
  }(on, text));
}

TEST_CASE("serial port write: a task that is destroyed while it writes leaves the port free") {
  bench on;
  const std::string text = long_text(100);
  const abandoned one = begin_write(on, text);
  on.run([](bench& at, std::coroutine_handle<> gone) -> task<void> {
    std::vector<end> ends;
    at.time.spawn(at.note("|second", ends));
    co_await at.sleep(milliseconds(20));
    CHECK(ends.empty());
    gone.destroy();
    co_await at.sleep(milliseconds(50));
    CHECK((ends == std::vector<end>{end::whole}));
    CHECK(at.wire.heard.ends_with("|second"));
  }(on, one.handle));
}

TEST_CASE("serial port write: a stop and a start at one moment end the writes that had begun") {
  bench on;
  const std::string text = long_text(100);
  on.run([](bench& at, std::string_view what) -> task<void> {
    std::vector<end> ends;
    at.time.spawn(at.note(what, ends));
    at.time.spawn(at.note("|second", ends));
    co_await at.time.yield(); // no time has gone since the first start()
    at.port.stop();
    at.port.start();
    co_await at.sleep(milliseconds(20));
    CHECK((ends == std::vector<end>{end::closed, end::closed}));
    CHECK(at.wire.heard.find("second") == std::string::npos);
  }(on, text));
}

TEST_CASE("serial port write: a port that is destroyed while a task writes or waits panics") {
  for (const bool waits : {false, true}) {
    const auto [panicked, message] = vtr::testing::panics_with([&] {
      auto* const on = new bench;
      const abandoned one = begin_write(*on, "a text that is on its way");
      const abandoned two = begin_write(*on, "another");
      (waits ? one : two).handle.destroy();
      std::destroy_at(&on->port);
      std::_Exit(0);
    });
    CHECK(panicked);
    CHECK(message.contains("a port was destroyed while a task wrote to it"));
  }
}

TEST_CASE("serial port write: texts of several tasks go out whole, one after another") {
  bench on;
  on.run([](bench& at) -> task<void> {
    std::vector<end> ends;
    vtr::io::cancel_source stop;
    at.time.spawn(at.note("[the first label, which is long]", ends));
    at.time.spawn(at.note("[the second label]", ends));
    at.time.spawn(at.note("[never]", ends, stop.token())); // it gives up while it waits
    at.time.spawn(at.note("[the third label]", ends));
    at.world.after(milliseconds(5), [&stop] { stop.request_cancel(); });
    while (ends.size() < 4)
      co_await at.sleep(milliseconds(1));
    CHECK(std::ranges::count(ends, end::whole) == 3);
    std::string left = at.wire.heard;
    for (const std::string_view label :
         {"[the first label, which is long]", "[the second label]", "[the third label]"}) {
      const auto found = left.find(label);
      REQUIRE(found != std::string::npos);
      left.erase(found, label.size());
    }
    CHECK_EQ(left, "");
  }(on));
}

TEST_CASE("serial port write: a task that writes without end lets another one go between") {
  bench on;
  on.run([](bench& at) -> task<void> {
    bool ended = false;
    std::vector<end> ends;
    at.time.spawn([](bench& of, bool& stop) -> task<void> {
      while (!stop)
        co_await of.port.write(of.time, "a line of a log\r\n");
    }(at, ended));
    at.time.spawn(at.note("[label]", ends));
    co_await at.sleep(milliseconds(100)); // six lines
    ended = true;
    CHECK((ends == std::vector<end>{end::whole}));
    CHECK(at.wire.heard.find("\n[label]a line") != std::string::npos);
    co_await at.sleep(milliseconds(100));
  }(on));
}

TEST_CASE("serial port ask: the answer is the line that comes after the question") {
  bench on;
  on.run([](bench& at) -> task<void> {
    at.wire.on_line = [&at](std::string_view line) {
      if (line == "S")
        at.world.after(milliseconds(30), [&at] { at.wire.sends(at.world, "S S  12.50 kg\r\n"); });
    };
    std::array<char, 32> room;
    // At once after the start, when a line would be taken for the rest of one.
    auto weight = co_await at.port.ask(at.time, "S\r\n", room, seconds(1));
    REQUIRE(weight.has_value());
    CHECK_EQ(*weight, "S S  12.50 kg");
    CHECK_EQ(at.port.stats().dropped(), 0u);
    // Two lines wait that nobody asked for, and a third is on its way.
    at.wire.sends(at.world, "old\r\nolder\r\nS S  99");
    co_await at.sleep(milliseconds(25));
    at.wire.sends(at.world, ".99 kg\r\n");
    weight = co_await at.port.ask(at.time, "S\r\n", room, seconds(1));
    REQUIRE(weight.has_value());
    CHECK_EQ(*weight, "S S  12.50 kg");
    CHECK_EQ(at.port.stats().dropped(), 0u); // they were whole, and nobody's
  }(on));
}

TEST_CASE("serial port ask: a line that comes while the question waits for its turn is no answer") {
  bench on;
  const std::string label = long_text(100); // 104 ms
  on.run([](bench& at, std::string_view what) -> task<void> {
    at.wire.on_line = [&at](std::string_view line) {
      if (line.ends_with("S"))
        at.world.after(milliseconds(30), [&at] { at.wire.sends(at.world, "S S  12.50 kg\r\n"); });
    };
    std::array<char, 32> room;
    std::vector<end> ends;
    co_await at.sleep(seconds(1));
    at.time.spawn(at.note(what, ends));
    co_await at.time.yield(); // it has its turn
    at.world.after(milliseconds(20), [&at] { at.wire.sends(at.world, "S S  99.99 kg\r\n"); });
    const auto weight = co_await at.port.ask(at.time, "S\r\n", room, seconds(1));
    REQUIRE(weight.has_value());
    CHECK_EQ(*weight, "S S  12.50 kg");
    CHECK((ends == std::vector<end>{end::whole}));
  }(on, label));
}

TEST_CASE("serial port ask: an old line that is still in the UART is no answer") {
  bench on;
  on.run([](bench& at) -> task<void> {
    at.wire.on_line = [&at](std::string_view) {
      at.world.after(milliseconds(30), [&at] { at.wire.sends(at.world, "12.50 kg\r\n"); });
    };
    co_await at.sleep(seconds(1));
    at.wire.sends(at.world, "99.99 kg\r\n");
    at.holds_the_loop(milliseconds(50));
    std::array<char, 32> room;
    const auto weight = co_await at.port.ask(at.time, "S\r\n", room, seconds(1));
    REQUIRE(weight.has_value());
    CHECK_EQ(*weight, "12.50 kg");
  }(on));
}

TEST_CASE("serial port ask: right behind a reader that was canceled it asks, and panics not") {
  bench on;
  on.run([](bench& at) -> task<void> {
    at.wire.on_line = [&at](std::string_view) {
      at.world.after(milliseconds(30), [&at] { at.wire.sends(at.world, "12.50 kg\r\n"); });
    };
    co_await at.sleep(seconds(1));
    vtr::io::cancel_source stop;
    bool ended = false, had_a_line = false;
    at.time.spawn([](bench& of, vtr::io::cancel_token until, bool& over, bool& line) -> task<void> {
      std::array<char, 32> room;
      line = (co_await of.port.read_line(room, until)).has_value();
      over = true;
    }(at, stop.token(), ended, had_a_line));
    co_await at.sleep(milliseconds(10));
    at.wire.sends(at.world, "99.99 kg\r\n"); // an old line, which nobody has taken from the UART
    at.holds_the_loop(milliseconds(50));
    stop.request_cancel();
    CHECK(!ended);
    std::array<char, 32> room;
    const auto weight = co_await at.port.ask(at.time, "S\r\n", room, seconds(1));
    CHECK(weight == "12.50 kg");
    CHECK(ended);
    CHECK(!had_a_line);
  }(on));
}

TEST_CASE("serial port ask: questions of several tasks take turns, each until its answer") {
  bench on;
  on.run([](bench& at) -> task<void> {
    at.wire.on_line = [&at](std::string_view line) { // "B" has no answer
      if (line.ends_with("A") || line.ends_with("C"))
        at.world.after(milliseconds(30), [&at, name = line.back()] {
          at.wire.sends(at.world, std::string("it is ") + name + "\r\n");
        });
    };
    co_await at.sleep(seconds(1));
    std::string order;
    const auto asks = [](bench& of, std::string question, std::string& out) -> task<void> {
      std::array<char, 32> room;
      const char name = question[0];
      const auto got = co_await of.port.ask(of.time, question, room, milliseconds(200));
      out += got ? std::string(*got) + ";" : std::string("none for ") + name + ";";
    };
    std::vector<end> ends;
    const instant began = at.world.now();
    at.time.spawn(asks(at, "A\r\n", order));
    at.time.spawn(asks(at, "B\r\n", order));
    at.time.spawn(at.note("[label]\r\n", ends));
    at.time.spawn(asks(at, "C\r\n", order));
    co_await at.sleep(milliseconds(120));
    CHECK_EQ(order, "it is A;");
    CHECK_EQ(at.wire.heard, "A\r\n"); // B waits until the wire was quiet for a tenth of a second
    co_await at.sleep(milliseconds(80));
    CHECK_EQ(at.wire.heard, "A\r\nB\r\n"); // the rest waits for B's patience
    co_await at.sleep(milliseconds(300));
    CHECK_EQ(order, "it is A;none for B;it is C;");
    CHECK_EQ(at.wire.heard, "A\r\nB\r\n[label]\r\nC\r\n");
    CHECK((ends == std::vector<end>{end::whole}));
    CHECK(at.world.now() <= began + milliseconds(501));
  }(on));
}

TEST_CASE("serial port ask: a stop ends the one that waits for its answer and those behind it") {
  for (const bool starts : {false, true}) {
    bench on;
    on.run([](bench& at, bool again) -> task<void> {
      const auto asks = [](bench& of, int& closed) -> task<void> {
        std::array<char, 32> room;
        try {
          (void)co_await of.port.ask(of.time, "S\r\n", room, seconds(2));
        } catch (const vtr::state_conflict& why) {
          closed += why.code() == vtr::errc::closed;
        }
      };
      int closed = 0;
      co_await at.sleep(seconds(1));
      at.time.spawn(asks(at, closed));
      at.time.spawn(asks(at, closed));
      co_await at.sleep(milliseconds(100));
      CHECK_EQ(at.wire.heard, "S\r\n");
      at.port.stop();
      if (again)
        at.port.start();
      CHECK_EQ(closed, 1); // at once
      co_await at.sleep(milliseconds(10));
      CHECK_EQ(closed, 2);
      CHECK_EQ(at.wire.heard, "S\r\n");
    }(on, starts));
  }
}

TEST_CASE("serial port ask: beside a task that reads lines it panics, and that task beside it") {
  for (const bool reads_first : {false, true}) {
    const auto [panicked, message] = vtr::testing::panics_with([&] {
      bench on;
      on.run([](bench& at, bool first) -> task<void> {
        const auto reads = [](bench& of) -> task<void> {
          std::array<char, 32> room;
          (void)co_await of.port.read_line(room);
        };
        co_await at.sleep(seconds(1));
        if (first)
          at.time.spawn(reads(at));
        else
          at.world.after(milliseconds(50), [&] { at.time.spawn(reads(at)); });
        co_await at.sleep(milliseconds(1));
        std::array<char, 32> room;
        (void)co_await at.port.ask(at.time, "S\r\n", room, milliseconds(200));
        std::_Exit(0);
      }(on, reads_first));
    });
    CHECK(panicked);
    CHECK(message.contains(reads_first ? "ask() while another task waits for a line"
                                       : "two tasks wait for a line"));
  }
}

TEST_CASE("serial port ask: a device that says nothing is given up after the patience") {
  bench on;
  on.run([](bench& at) -> task<void> {
    std::array<char, 32> room;
    co_await at.sleep(seconds(1));
    const instant began = at.world.now();
    const auto weight = co_await at.port.ask(at.time, "S\r\n", room, seconds(2));
    CHECK(!weight.has_value());
    CHECK_EQ(at.wire.heard, "S\r\n");
    const auto took = at.world.now() - began;
    CHECK(took >= seconds(2) + at.characters(3)); // from the end of the question on
    CHECK(took <= seconds(2) + at.characters(6));
    at.wire.stands_still = true;
    vtr::errc why{};
    try {
      (void)co_await at.port.ask(at.time, "S\r\n", room, seconds(2));
    } catch (const vtr::io_failure& e) {
      why = e.code();
    }
    CHECK(why == vtr::errc::timed_out);
    at.port.stop();
    try {
      (void)co_await at.port.ask(at.time, "S\r\n", room, seconds(2));
    } catch (const vtr::state_conflict& e) {
      why = e.code();
    }
    CHECK(why == vtr::errc::closed);
  }(on));
}

TEST_CASE("serial port write: tasks that write at random times send each text whole, or say so") {
  for (std::uint64_t seed = 1; seed <= 60; ++seed) {
    vtr::random::seeded_source random(seed);
    const auto below = [&random](std::uint64_t most) {
      std::array<std::byte, 8> bytes{};
      (void)random.fill(bytes); // this one always can
      std::uint64_t value = 0;
      for (const std::byte one : bytes)
        value = value << 8 | std::to_integer<std::uint64_t>(one);
      return value % most;
    };
    constexpr std::array<std::uint32_t, 4> rates{1'200, 9'600, 115'200, 921'600};
    bench on(rates[below(4)], 8u << below(4));
    std::vector<std::string> texts;
    for (char name = 'A'; name < 'G'; ++name)
      texts.push_back(std::string(1, name) + long_text(below(150)) + ".");
    std::vector<end> ends;
    on.run([](bench& at, auto& all, auto& how, auto draw) -> task<void> {
      for (const std::string& text : all) {
        at.time.spawn(at.note(text, how));
        co_await at.sleep(at.characters(static_cast<std::int64_t>(draw(100))));
      }
      for (int looks = 0; how.size() < all.size() && looks < 10'000; ++looks)
        co_await at.sleep(at.characters(1));
    }(on, texts, ends, below));
    CHECK(ends == std::vector<end>(texts.size(), end::whole));
    std::string left = on.wire.heard;
    for (const std::string& text : texts) {
      const auto found = left.find(text);
      REQUIRE(found != std::string::npos);
      left.erase(found, text.size());
    }
    CHECK_EQ(left, "");
  }
}

TEST_CASE("serial port write: its failure has words") {
  CHECK_EQ(std::string_view(describe(serial::write_error::stands_still)),
           "the serial port sends nothing");
  CHECK(to_errc(serial::write_error::stands_still) == vtr::errc::timed_out);
}

namespace {

// The simulated UART under the contract of its kind, and one that forgets the last character.
struct sim_rig {
  static constexpr std::size_t depth = 16;
  vtr::sim::world world{};
  serial::testing::sim_receiver wire{};
  sim_rig() { wire.sends_in_time(world); }
  auto& uart() { return wire; }
  void arrives(char c) { wire.arrives({c}); }
  bool raised() { return wire.raised(); }
  void passes() { world.wait(world.now() + serial::testing::character_time(wire.rate)); }
  std::string out() { return wire.heard; }
};
struct hasty_uart : serial::testing::sim_receiver { // it looks at its memory, not at the pin
  bool drained() const noexcept { return waits() <= 1; }
};
struct hasty_rig : sim_rig {
  hasty_uart wire{};
  hasty_rig() { wire.sends_in_time(world); }
  auto& uart() { return wire; }
  std::string out() { return wire.heard; }
};

} // namespace

TEST_CASE("serial contract: the simulated UART keeps a sender's promises, and a hasty one does "
          "not") {
  CHECK_EQ(serial::testing::broken_sender_promise<sim_rig>(), "");
  CHECK_EQ(serial::testing::broken_sender_promise<hasty_rig>(),
           "it is not drained while the last one is on the wire");
}
