// usb_device::typing, what somebody types at the computer: what is a line and what the terminal
// shows of it, what waits and what is thrown away, whose line it is when ports open and close, and
// a port that sends back all that it gets, at every lag and in every size of its packets.
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb_device/typing.hpp>

#include "usb_device_bench.hpp"

using namespace usb_device_tests;
using vtr::usb_device::typed_line;
using vtr::usb_device::typing;

namespace {

// A program that reads, on the bench's device.
struct desk : bench {
  typing keys{};
  std::vector<std::string> lines{}; // that the program was given
  std::string pressed{};            // and the keys
  std::string answer{};             // what it says to each line; the line comes behind it
  vtr::task<void> program{};

  desk() {
    also = [this] {
      if (keys.serve(text, chip))
        device.poll();
      (void)keys.resume();
    };
  }
  void run(vtr::task<void> what) {
    program = std::move(what);
    program.handle().resume();
  }
  vtr::task<void> read_lines() {
    for (;;) {
      const auto line = co_await keys.read_line();
      lines.emplace_back(line.view());
      if (!answer.empty()) {
        text.add(answer);
        text.add(line);
        text.add("\n");
      }
    }
  }
  vtr::task<void> read_keys() {
    for (;;)
      pressed.push_back(co_await keys.read());
  }
  // The computer sends, a packet at a time, and waits when the device does not take one. False:
  // some of it is still in the computer after `patience_ms`.
  bool type(std::string_view what, std::size_t packet = 64, unsigned patience_ms = 20) {
    std::uint64_t end = cable.now() + patience_ms * ticks_per_ms;
    while (!what.empty()) {
      const std::string_view part = what.substr(0, packet);
      if (host.out(2, std::as_bytes(std::span(part))) == answer_ack) {
        what.remove_prefix(part.size());
        end = cable.now() + patience_ms * ticks_per_ms;
      } else if (cable.now() >= end) {
        return false;
      }
      host.idle(50 * ticks_per_us);
    }
    return true;
  }
  static constexpr auto answer_ack = vtr::usb_device::testing::answer::ack;
  // A terminal without an echo, until the board listens: the question goes out and has no answer.
  std::string open_terminal() { return open_and_read(250); }
  // The program reads lines, and a terminal is open.
  bool ready() {
    run(read_lines());
    return plug_in() && open_terminal() == "\x01\x02";
  }
};

using all = std::vector<std::string>;
constexpr std::string_view gone_text =
    "[what was typed while the program did not listen is gone]\r\n";
constexpr std::string_view echo_text =
    "[this port sends back what the board says: what you type here is not heard]\r\n";

} // namespace

TEST_CASE("usb-device typing: a line is shown while it is typed, and the program gets it") {
  desk d;
  REQUIRE(d.ready());
  CHECK(d.type("tem", 1));
  CHECK_EQ(d.read(2), "tem");
  CHECK(d.lines.empty());
  CHECK(d.type("p\r", 1));
  CHECK_EQ(d.read(2), "p\r\n");
  CHECK(d.lines == all{"temp"});
  CHECK_EQ(d.wrong(), "");
}

TEST_CASE("usb-device typing: CR, LF and CR LF end a line, also in two packets") {
  for (const std::size_t packet : {1u, 2u, 3u, 64u}) {
    desk d;
    REQUIRE(d.ready());
    CHECK(d.type("a\rb\nc\r\nd\r\n\r\ne\n\nf\r", packet));
    (void)d.read(2);
    CHECK(d.lines == (all{"a", "b", "c", "d", "", "e", "", "f"}));
    CHECK_EQ(d.wrong(), "");
  }
}

TEST_CASE("usb-device typing: Backspace takes a whole character back, and stops at the start") {
  desk d;
  REQUIRE(d.ready());
  CHECK(d.type("ab\x7f\b\b\bx\xc3\xa4\xe2\x82\xac\x7f\x7fy\r", 1));
  const std::string back = "\b \b";
  CHECK_EQ(d.read(5), "ab" + back + back + "x\xc3\xa4\xe2\x82\xac" + back + back + "y\r\n");
  CHECK(d.lines == all{"xy"});
}

TEST_CASE("usb-device typing: NUL, control characters and arrow keys are nothing in a line") {
  desk d;
  REQUIRE(d.ready());
  using namespace std::string_view_literals;
  CHECK(d.type("a\0b\x1b[Ac\x1b[1;5Dd\x1bOPe\x1b[3~f\x03g\x1bh\ti\x1b[\rj\r"sv, 1));
  (void)d.read(5);
  CHECK(d.lines == (all{"abcdefgh i", "j"}));
}

TEST_CASE("usb-device typing: half a character of UTF-8 is given as it came") {
  desk d;
  REQUIRE(d.ready());
  CHECK(d.type("\xe2\x82\r"));
  (void)d.read(2);
  CHECK(d.lines == all{"\xe2\x82"});
}

TEST_CASE("usb-device typing: 80 characters are a line, and one more is told and not given") {
  const std::string fits(typed_line::most, 'x');
  CHECK_EQ(fits.size(), 80u);
  desk d;
  REQUIRE(d.ready());
  CHECK(d.type(fits + "\r"));
  (void)d.read(5);
  CHECK(d.lines == all{fits});
  d.lines.clear();
  CHECK(d.type(fits + "y"));
  // Told at once, before the line has its end.
  CHECK_EQ(d.read(5), fits + "\r\n[a line has at most 80 characters: this one is not taken]\r\n");
  CHECK(d.type("and the rest \x7f\ron\r"));
  CHECK_EQ(d.read(5), "on\r\n");
  CHECK(d.lines == all{"on"});
  CHECK_EQ(d.wrong(), "");
}

TEST_CASE("usb-device typing: a paste of 10,000 characters is read whole and shown whole") {
  std::string paste, shown;
  all want;
  while (paste.size() < 10'000) {
    want.push_back("line " + std::to_string(want.size()));
    paste += want.back() + "\n";
    shown += want.back() + "\r\n";
  }
  desk d;
  REQUIRE(d.ready());
  std::string seen;
  for (std::string_view left = paste; !left.empty();) {
    const std::string_view part = left.substr(0, 64);
    if (d.host.out(2, std::as_bytes(std::span(part))) == desk::answer_ack)
      left.remove_prefix(part.size());
    seen += d.take_one();
  }
  seen += d.read(20);
  CHECK(d.lines == want);
  CHECK(seen == shown);
  CHECK_EQ(d.wrong(), "");
}

TEST_CASE("usb-device typing: who types to a program that says too much is heard all the same") {
  desk d;
  REQUIRE(d.ready());
  const auto keep_full = d.also;
  d.also = [&] {
    while (d.text.room() > 100)
      d.text.add("on and on\n");
    keep_full();
  };
  CHECK(d.type("stop\r", 1));
  (void)d.read(150);
  CHECK(d.lines == all{"stop"});
}

TEST_CASE("usb-device typing: read() gives each key at once, Enter as a line end, and shows none") {
  desk d;
  d.run(d.read_keys());
  REQUIRE(d.plug_in());
  CHECK_EQ(d.open_terminal(), "\x01\x02");
  using namespace std::string_view_literals;
  CHECK(d.type("y", 1));
  CHECK_EQ(d.pressed, "y");
  CHECK(d.type("\r\n\r\0\x1b[A\x7f^"sv, 1));
  CHECK_EQ(d.read(5), "");
  CHECK_EQ(d.pressed, "y\n\n\x1b[A\x7f^");
}

namespace {

vtr::task<void> read_one_of_each(desk& d) {
  const auto first = co_await d.keys.read_line();
  d.lines.emplace_back(first.view());
  d.pressed.push_back(co_await d.keys.read());
  const auto second = co_await d.keys.read_line();
  d.lines.emplace_back(second.view());
}

} // namespace

TEST_CASE("usb-device typing: a key and lines are read in turn from one packet") {
  desk d;
  d.run(read_one_of_each(d));
  REQUIRE(d.plug_in());
  (void)d.open_terminal();
  CHECK(d.type("first\r\nysecond\r\n"));
  (void)d.read(2);
  CHECK(d.lines == (all{"first", "second"}));
  CHECK_EQ(d.pressed, "y");
  CHECK(d.program.done());
}

namespace {

// The time that a program computes, until the test ends it.
struct moment {
  bool busy = true;
  std::coroutine_handle<> waits{};
  [[nodiscard]] bool await_ready() const noexcept { return !busy; }
  void await_suspend(std::coroutine_handle<> who) noexcept { waits = who; }
  void await_resume() const noexcept {}
  void end() {
    busy = false;
    waits.resume();
  }
};
// Reads one line, is busy for `work`, and reads on.
vtr::task<void> read_and_compute(desk& d, moment& work) {
  const auto first = co_await d.keys.read_line();
  d.lines.emplace_back(first.view());
  co_await work;
  co_await d.read_lines();
}

} // namespace

TEST_CASE("usb-device typing: what is typed while the program computes waits for it") {
  desk d;
  moment work;
  d.run(read_and_compute(d, work));
  REQUIRE(d.plug_in());
  (void)d.open_terminal();
  CHECK(d.type("go\r"));
  (void)d.read(2);
  // The device has room for some packets, and then the computer waits.
  std::string many;
  for (unsigned n = 0; n < 40; ++n)
    many += "line " + std::to_string(10 + n) + "\n";
  CHECK(!d.type(many));
  d.host.idle(4000 * ticks_per_ms);
  CHECK(d.lines == all{"go"});
  work.end();
  (void)d.read(20);
  REQUIRE(d.lines.size() > 10);
  for (std::size_t n = 1; n < d.lines.size(); ++n)
    CHECK_EQ(d.lines[n], "line " + std::to_string(9 + n));
  CHECK_EQ(d.wrong(), "");
}

TEST_CASE("usb-device typing: after five seconds without a reader nothing makes a terminal wait") {
  desk d;
  moment work;
  d.run(read_and_compute(d, work));
  REQUIRE(d.plug_in());
  (void)d.open_terminal();
  CHECK(d.type("go\rlamp on\rlam", 1));
  (void)d.read(5);
  CHECK(!d.type(std::string(300, 'x') + "\r"));
  d.host.idle(5000 * ticks_per_ms);
  CHECK(d.type(std::string(300, 'y') + "\rheater o")); // the computer gets rid of all
  CHECK(!d.chip.watching());                           // and the processor can sleep
  CHECK_EQ(d.read(5), "");
  work.end();
  CHECK_EQ(d.read(5), gone_text); // once
  CHECK(d.type("n\rlamp off\r")); // the rest of a line whose beginning is gone is none
  CHECK_EQ(d.read(5), "lamp off\r\n");
  CHECK(d.lines == (all{"go", "lamp off"}));
  CHECK_EQ(d.wrong(), "");
}

TEST_CASE("usb-device typing: before the first read all is thrown away, and then it is told") {
  desk d;
  REQUIRE(d.plug_in());
  CHECK_EQ(d.open_and_read(150), ""); // no question, since nobody listens
  CHECK(d.type(std::string(1000, 'x') + "\r"));
  d.text.add("ready\n");
  CHECK_EQ(d.read(5), "ready\r\n");
  d.run(d.read_lines());
  CHECK(d.type("on\r"));
  CHECK_EQ(d.read(250), "\x01\x02" + std::string(gone_text) + "on\r\n");
  CHECK(d.lines == all{"on"});
}

TEST_CASE("usb-device typing: a program that only says asks nothing") {
  desk d;
  d.text.add("hello\n");
  REQUIRE(d.plug_in());
  CHECK_EQ(d.open_and_read(300), "hello\r\n");
}

namespace {

vtr::task<void> read_until(desk& d, vtr::io::cancel_token stop, bool& stopped) {
  const std::optional<typed_line> line = co_await d.keys.read_line(stop);
  stopped = !line.has_value();
  if (line)
    d.lines.emplace_back(line->view());
}

} // namespace

TEST_CASE("usb-device typing: a read that is stopped keeps what was typed for the next") {
  desk d;
  vtr::io::cancel_source stop;
  bool stopped = false;
  d.run(read_until(d, stop.token(), stopped));
  REQUIRE(d.plug_in());
  (void)d.open_terminal();
  CHECK(d.type("lam"));
  CHECK_EQ(d.read(2), "lam");
  stop.request_cancel();
  d.host.idle(ticks_per_ms);
  CHECK(d.program.done());
  CHECK(stopped);
  CHECK(d.type("p o"));
  d.run(d.read_lines());
  CHECK(d.type("n\r"));
  CHECK_EQ(d.read(2), "p on\r\n");
  CHECK(d.lines == all{"lamp on"});
}

TEST_CASE("usb-device typing: a token that was requested before stops the read at once") {
  desk d;
  vtr::io::cancel_source stop;
  stop.request_cancel();
  bool stopped = false;
  d.run(read_until(d, stop.token(), stopped));
  CHECK(d.program.done());
  CHECK(stopped);
}

TEST_CASE(
    "usb-device typing: a task that is destroyed while it reads leaves the place to another") {
  desk d;
  REQUIRE(d.ready());
  CHECK(d.type("lam"));
  d.program = {};
  d.run(d.read_lines());
  CHECK(d.type("p\r"));
  CHECK(d.lines == all{"lamp"});
}

TEST_CASE("usb-device typing: two tasks that read are a panic") {
  const auto [died, said] = vtr::testing::panics_with([] {
    desk d;
    d.run(d.read_lines());
    auto other = d.read_keys();
    other.handle().resume();
  });
  CHECK(died);
  CHECK(said.contains("two tasks read what is typed"));
}

TEST_CASE("usb-device typing: a line whose terminal closes before its end is none") {
  for (const bool falls : {true, false}) { // some programs open the port and never clear DTR
    desk d;
    REQUIRE(d.ready());
    CHECK(d.type("lamp o"));
    if (falls)
      CHECK(d.dtr(false) == ending::done);
    CHECK(d.dtr(true) == ending::done);
    CHECK(d.type("fan on\r"));
    (void)d.read(300);
    CHECK(d.lines == all{"fan on"});
    CHECK_EQ(d.wrong(), "");
  }
}

TEST_CASE("usb-device typing: whole lines of a terminal that has closed still count") {
  // As `printf 'temperature\n' > /dev/ttyACM0` does: it opens, sends and closes at once.
  desk d;
  d.answer = "you said ";
  d.run(d.read_lines());
  REQUIRE(d.plug_in());
  d.host.idle(50 * ticks_per_ms);
  CHECK(d.dtr(true) == ending::done);
  CHECK(d.type("temperature\nlam"));
  CHECK(d.dtr(false) == ending::done);
  d.host.idle(5 * ticks_per_ms);
  CHECK(d.lines == all{"temperature"});
  // Who opens the port next reads the answer, and what they type does not go on behind "lam".
  CHECK_EQ(d.open_and_read(250), "\x01\x02temperature\r\nyou said temperature\r\nlam\r\n");
  CHECK_EQ(d.wrong(), "");
}

TEST_CASE("usb-device typing: lines of two terminals stay apart while the program computes") {
  desk d;
  moment work;
  d.run(read_and_compute(d, work));
  REQUIRE(d.plug_in());
  (void)d.open_terminal();
  CHECK(d.type("go\r"));
  CHECK(d.type("one\rtw"));
  CHECK(d.dtr(false) == ending::done);
  CHECK(d.dtr(true) == ending::done);
  CHECK(d.type("three\r"));
  d.host.idle(500 * ticks_per_ms);
  work.end();
  (void)d.read(300);
  CHECK(d.lines == (all{"go", "one", "three"}));
}

TEST_CASE("usb-device typing: a reset of the bus ends a line, and typing goes on after it") {
  desk d;
  REQUIRE(d.ready());
  CHECK(d.type("lam"));
  REQUIRE(d.host.meet());
  CHECK_EQ(d.open_terminal(), "\x01\x02lam\r\n");
  CHECK(d.type("on\r"));
  CHECK(d.lines == all{"on"});
}

TEST_CASE("usb-device typing: a terminal that never sets DTR is heard") {
  desk d;
  d.run(d.read_lines());
  REQUIRE(d.plug_in());
  CHECK_EQ(d.read(300), "\x01\x02");
  CHECK(d.type("on\r"));
  CHECK_EQ(d.read(5), "on\r\n");
  CHECK(d.lines == all{"on"});
}

TEST_CASE("usb-device typing: a computer that sends and never reads is heard after a second") {
  desk d;
  d.run(d.read_lines());
  REQUIRE(d.plug_in());
  CHECK(d.dtr(true) == ending::done);
  CHECK(d.type("on\r"));
  d.host.idle(900 * ticks_per_ms);
  CHECK(d.lines.empty());
  d.host.idle(200 * ticks_per_ms);
  CHECK(d.lines == all{"on"});
}

TEST_CASE("usb-device typing: the question's characters typed by hand mean nothing after a line") {
  for (const std::string_view typed : {std::string_view("\x01\x02"), std::string_view("^A^B")}) {
    desk d;
    REQUIRE(d.ready());
    CHECK(d.type("on\r"));
    CHECK(d.type(typed, 1));
    CHECK(d.type("off\r"));
    (void)d.read(5);
    const std::string shown = typed.front() == '^' ? std::string(typed) : "";
    CHECK(d.lines == (all{"on", shown + "off"}));
    CHECK_EQ(d.wrong(), "");
  }
}

TEST_CASE("usb-device typing: a key closes the question as a line does") {
  desk d;
  d.run(d.read_keys());
  REQUIRE(d.plug_in());
  (void)d.open_terminal();
  CHECK(d.type("y\x01\x02z", 1));
  CHECK_EQ(d.pressed, "y\x01\x02z");
}

namespace {

// A port of Linux before a terminal has set it up: what the board says comes back, as the line
// discipline shows it (n_tty.c: ECHO, ECHOCTL, ICRNL, ONLCR), or as it is.
struct echoing {
  desk* board;
  std::uint64_t lag;  // ticks until it is sent back
  std::size_t packet; // the most in one packet
  bool shows = true;  // a control character as '^' and a letter
  std::string seen{};
  std::uint64_t sent_back = 0;
  struct piece {
    std::uint64_t due;
    char what;
  };
  std::deque<piece> back{};

  void give_back(char c) {
    const auto push = [&](char one) { back.push_back({board->cable.now() + lag, one}); };
    if (!shows)
      return push(c);
    if (c == '\r' || c == '\n') {
      push('\r');
      return push('\n');
    }
    if (static_cast<unsigned char>(c) < ' ' || c == '\x7f') {
      push('^');
      return push(static_cast<char>(c ^ 0x40));
    }
    push(c);
  }
  void run(unsigned ms) {
    const std::uint64_t end = board->cable.now() + ms * ticks_per_ms;
    while (board->cable.now() < end) {
      for (const char c : board->take_one()) {
        seen.push_back(c);
        give_back(c);
      }
      std::string due;
      for (const piece& one : back)
        if (one.due <= board->cable.now() && due.size() < packet)
          due.push_back(one.what);
      if (!due.empty() && board->host.out(2, std::as_bytes(std::span(due))) == desk::answer_ack) {
        back.erase(back.begin(), back.begin() + static_cast<std::ptrdiff_t>(due.size()));
        sent_back += due.size();
      }
      board->host.idle(250 * ticks_per_us);
    }
  }
};

} // namespace

TEST_CASE("usb-device typing: a port that sends all back gives no command and no circle") {
  for (const bool shows : {true, false})
    for (const std::size_t packet : {1u, 2u, 3u, 4u, 5u, 7u, 63u, 64u})
      for (const unsigned lag_ms : {0u, 1u, 20u, 99u, 101u, 150u, 400u, 3000u}) {
        desk d;
        d.answer = "I do not know ";
        d.text.add("Type lamp on\nlamp on\n");
        d.run(d.read_lines());
        REQUIRE(d.plug_in());
        CHECK(d.dtr(true) == ending::done);
        echoing port{.board = &d, .lag = lag_ms * ticks_per_ms, .packet = packet, .shows = shows};
        port.run(300 + 2 * lag_ms);
        d.text.add("lamp on\n");
        port.run(50 + 2 * lag_ms);
        CHECK(d.lines.empty());
        CHECK_EQ(port.seen,
                 "\x01\x02Type lamp on\r\nlamp on\r\n" + std::string(echo_text) + "lamp on\r\n");
        CHECK(port.back.empty());
        CHECK_EQ(d.wrong(), "");
      }
}

TEST_CASE("usb-device typing: the same when the program first listens with such a port open") {
  for (const std::size_t packet : {1u, 5u, 64u})
    for (const unsigned lag_ms : {0u, 1u, 20u, 99u}) {
      desk d;
      d.answer = "I do not know ";
      REQUIRE(d.plug_in());
      CHECK(d.dtr(true) == ending::done);
      echoing port{.board = &d, .lag = lag_ms * ticks_per_ms, .packet = packet};
      port.run(150);
      // More than the device keeps, so that the answer to the question comes behind it.
      for (unsigned n = 0; n < 12; ++n)
        d.text.add("lamp on, or lamp off\n");
      d.text.add("lamp on\n");
      port.run(2);
      d.run(d.read_lines());
      port.run(2000);
      CHECK(d.lines.empty());
      CHECK(port.seen.contains("\x01\x02"));
      CHECK(port.seen.ends_with(echo_text));
      CHECK(port.back.empty());
      CHECK_EQ(d.wrong(), "");
    }
}

TEST_CASE(
    "usb-device typing: such a port that opens while nobody reads is known at the next read") {
  desk d;
  moment work;
  d.run(read_and_compute(d, work));
  REQUIRE(d.plug_in());
  (void)d.open_terminal();
  CHECK(d.type("go\r"));
  d.host.idle(6000 * ticks_per_ms); // what is typed now is thrown away
  CHECK(d.dtr(false) == ending::done);
  CHECK(d.dtr(true) == ending::done);
  echoing port{.board = &d, .lag = ticks_per_ms, .packet = 1};
  port.run(500);
  work.end();
  d.text.add("lamp on\n");
  port.run(500);
  CHECK(d.lines == all{"go"});
  CHECK(port.back.empty());
  CHECK(port.seen.ends_with(std::string(echo_text) + "lamp on\r\n"));
}

TEST_CASE("usb-device typing: a second opening by the cure makes such a port heard") {
  // `stty -echo` opens the port beside the terminal, which stays: DTR rises again.
  desk d;
  d.run(d.read_lines());
  REQUIRE(d.plug_in());
  CHECK(d.dtr(true) == ending::done);
  echoing port{.board = &d, .lag = 0, .packet = 1};
  port.run(400);
  CHECK(d.type("on\r"));
  d.host.idle(5 * ticks_per_ms);
  CHECK(d.lines.empty());
  CHECK_EQ(d.open_terminal(), "\x01\x02");
  CHECK(d.type("on\r"));
  CHECK_EQ(d.read(5), "on\r\n");
  CHECK(d.lines == all{"on"});
}

TEST_CASE("usb-device typing: a line that is sent into such a port at its opening is no circle") {
  for (const unsigned lag_ms : {0u, 5u, 90u, 150u, 400u}) {
    desk d;
    d.answer = "I do not know ";
    d.run(d.read_lines());
    REQUIRE(d.plug_in());
    CHECK(d.dtr(true) == ending::done);
    CHECK(d.type("temperature\n"));
    echoing port{.board = &d, .lag = lag_ms * ticks_per_ms, .packet = 1};
    port.run(3000);
    CHECK(d.lines == (lag_ms < 100 ? all{} : all{"temperature"}));
    CHECK(port.sent_back < 300);
    CHECK(port.back.empty());
    CHECK(port.seen.ends_with(echo_text));
  }
}

TEST_CASE("usb-device typing: a long paste into such a port at its opening ends too") {
  desk d;
  d.answer = "I do not know ";
  d.run(d.read_lines());
  REQUIRE(d.plug_in());
  CHECK(d.dtr(true) == ending::done);
  echoing port{.board = &d, .lag = 0, .packet = 64};
  for (unsigned n = 0; n < 60; ++n)
    for (const char c : std::string_view("a pasted line\n"))
      port.back.push_back({0, c});
  port.run(3000);
  CHECK(d.lines == all(d.lines.size(), "a pasted line"));
  CHECK(port.back.empty());
  CHECK(port.seen.ends_with(echo_text));
}

TEST_CASE("usb-device typing: a typed line is a value, and cannot be a view of nothing") {
  static_assert(!std::is_convertible_v<typed_line, std::string_view>);
  static_assert(std::is_convertible_v<const typed_line&, std::string_view>);
  typed_line line;
  CHECK(line.empty());
  CHECK(line == "");
  for (const char c : std::string_view("lamp on"))
    CHECK(line.add(c));
  const typed_line same = line;
  CHECK(line == same);
  CHECK(line == "lamp on");
  CHECK(line != "lamp");
  CHECK_EQ(std::string(line.c_str()), "lamp on");
  CHECK_EQ(line.size(), 7u);
  CHECK(line.take_back());
  CHECK_EQ(std::string(line.c_str()), "lamp o");
  CHECK(line != same);
}
