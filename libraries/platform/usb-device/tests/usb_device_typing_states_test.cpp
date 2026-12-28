// usb_device::typing where its states meet (decision 0280 has the table): a port that is closed,
// asked, heard or sends back all; a line that is whole or has lost something; and whatever can
// happen then: an opening, another one, a closing, a reset, a computer that sleeps or takes
// nothing, a read that begins, ends, or comes late. usb_device_typing_random_test mixes them.
#include <algorithm>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb_device/typing.hpp>

#include "usb_device_desk.hpp"

using namespace usb_device_tests;
using namespace std::string_view_literals;

// --- a line that has lost something ---------------------------------------------------------

TEST_CASE("usb-device typing: a line that began before the first read is not given") {
  desk d;
  REQUIRE(d.plug_in());
  (void)d.open_and_read(150);
  CHECK(d.type("do not ", 1));
  d.run(d.read_lines());
  CHECK_EQ(d.read(300), "\x01\x02" + std::string(cut_text));
  CHECK(d.type("delete\r", 1));
  CHECK_EQ(d.read(25), lost_text);
  CHECK(d.type("on\r", 1));
  CHECK_EQ(d.read(5), "on\r\n");
  CHECK(d.lines == all{"on"});
}

TEST_CASE("usb-device typing: a line that was whole before the first read does not cut the next") {
  desk d;
  REQUIRE(d.plug_in());
  (void)d.open_and_read(150);
  CHECK(d.type("old\r", 1));
  d.run(d.read_lines());
  CHECK_EQ(d.read(300), "\x01\x02" + std::string(lost_text));
  CHECK(d.type("on\r", 1));
  CHECK_EQ(d.read(5), "on\r\n");
  CHECK(d.lines == all{"on"});
}

TEST_CASE("usb-device typing: a port that closed before the first read cuts no later line") {
  desk d;
  REQUIRE(d.plug_in());
  (void)d.open_and_read(150);
  CHECK(d.type("do not ", 1));
  CHECK(d.dtr(false) == ending::done);
  d.run(d.read_lines());
  CHECK_EQ(d.open_and_read(300), "\x01\x02"); // who typed it is not there any more
  CHECK(d.type("on\r", 1));
  CHECK_EQ(d.read(5), "on\r\n");
  CHECK(d.lines == all{"on"});
}

TEST_CASE("usb-device typing: a second opening of an open port ends no line, whole or refused") {
  desk d;
  REQUIRE(d.ready());
  CHECK(d.type("do not ", 1));
  CHECK(d.dtr(true) == ending::done);
  (void)d.read(300);
  CHECK(d.type("delete\r", 1));
  CHECK(d.lines == all{"do not delete"});
  CHECK(d.type(std::string(90, 'x')));
  CHECK(d.dtr(true) == ending::done);
  (void)d.read(300);
  CHECK(d.type(" lamp on\r", 1));
  CHECK(d.type("fan on\r", 1));
  (void)d.read(25);
  CHECK(d.lines == (all{"do not delete", "fan on"}));
  CHECK_EQ(d.wrong(), "");
}

TEST_CASE("usb-device typing: what a reset of the bus loses is told, and the next line is whole") {
  desk d;
  moment work;
  d.run(read_and_compute(d, work));
  REQUIRE(d.plug_in());
  (void)d.open_terminal();
  CHECK(d.type("go\r"));
  (void)d.read(2);
  // Three openings while the program computes: one is used, one waits in the controller.
  CHECK(d.type("one\r"));
  CHECK(d.dtr(false) == ending::done);
  CHECK(d.dtr(true) == ending::done);
  CHECK(d.type("two\r"));
  CHECK(d.dtr(false) == ending::done);
  REQUIRE(d.host.meet());
  work.end();
  CHECK_EQ(d.open_terminal(), "\x01\x02one\r\n" + std::string(lost_text));
  CHECK(d.type("undo\r", 1));
  (void)d.read(5);
  CHECK(d.lines == (all{"go", "one", "undo"}));
}

namespace {

vtr::task<void> read_line_key_lines(desk& d, moment& work) {
  const auto first = co_await d.keys.read_line();
  d.lines.emplace_back(first.view());
  co_await work;
  d.pressed.push_back(co_await d.keys.read());
  co_await d.read_lines();
}

} // namespace

TEST_CASE("usb-device typing: an Enter that read() takes ends a line that was cut") {
  desk d;
  moment work;
  d.run(read_line_key_lines(d, work));
  REQUIRE(d.plug_in());
  (void)d.open_terminal();
  CHECK(d.type("go\r"));
  (void)d.read(5);
  d.host.idle(6000 * ticks_per_ms);
  CHECK(d.type("x", 1));
  work.end();
  CHECK_EQ(d.read(600), cut_text);
  CHECK(d.type("\rlamp on\r", 1));
  CHECK_EQ(d.pressed, "\n");
  CHECK(d.lines == (all{"go", "lamp on"}));
}

namespace {

vtr::task<void> read_until_then_key(desk& d, vtr::io::cancel_token stop) {
  CHECK(!(co_await d.keys.read_line(stop)).has_value());
  d.pressed.push_back(co_await d.keys.read());
  co_await d.read_lines();
}

} // namespace

TEST_CASE("usb-device typing: a key that read() takes out of a line cuts that line") {
  desk d;
  vtr::io::cancel_source stop;
  d.run(read_until_then_key(d, stop.token()));
  REQUIRE(d.plug_in());
  (void)d.open_terminal();
  CHECK(d.type("do not", 1));
  stop.request_cancel();
  d.host.idle(ticks_per_ms);
  CHECK(d.type("! delete\r", 1));
  CHECK(d.type("on\r", 1));
  CHECK_EQ(d.pressed, "!");
  CHECK_EQ(d.read(5), "do not\r\n" + std::string(cut_text) + std::string(lost_text) + "on\r\n");
  CHECK(d.lines == all{"on"});
}

TEST_CASE(
    "usb-device typing: spaces that are lost cost the next line only when none follows them") {
  desk d;
  moment work;
  d.run(read_and_compute(d, work));
  REQUIRE(d.plug_in());
  (void)d.open_terminal();
  CHECK(d.type("go\r"));
  (void)d.read(5);
  d.host.idle(6000 * ticks_per_ms);
  CHECK(d.type(" ", 1));
  work.end();
  CHECK_EQ(d.read(600), cut_text); // it says what to do, and who does it is heard
  CHECK(d.type("\rlamp on\r", 1));
  CHECK_EQ(d.read(5), "lamp on\r\n");
  CHECK(d.lines == (all{"go", "lamp on"}));
}

// --- openings -------------------------------------------------------------------------------

TEST_CASE("usb-device typing: DTR that is set twice at an opening costs nothing") {
  for (const bool closes : {false, true}) {
    desk d;
    d.run(d.read_lines());
    REQUIRE(d.plug_in());
    CHECK(d.dtr(true) == ending::done);
    CHECK(d.dtr(true) == ending::done);
    std::string much, shown;
    all want;
    for (unsigned n = 0; n < (closes ? 1u : 12u); ++n) {
      want.push_back("line " + std::to_string(n));
      much += want.back() + "\n";
      shown += want.back() + "\r\n";
    }
    CHECK(d.type(much));
    if (closes)
      CHECK(d.dtr(false) == ending::done);
    CHECK_EQ(closes ? d.open_and_read(300) : d.read(400), "\x01\x02" + shown);
    CHECK(d.lines == want);
  }
}

TEST_CASE("usb-device typing: two scripts that write one after the other beside a terminal") {
  // `echo lamp on > /dev/ttyACM0`, twice, while `cat` reads there.
  desk d;
  REQUIRE(d.ready());
  CHECK(d.dtr(true) == ending::done);
  CHECK(d.type("lamp on\n"));
  (void)d.read(10);
  CHECK(d.dtr(true) == ending::done);
  CHECK(d.type("fan on\n"));
  (void)d.read(300);
  CHECK(d.lines == (all{"lamp on", "fan on"}));
}

// --- a port that sends back what it gets ----------------------------------------------------

TEST_CASE("usb-device typing: a first read while the computer takes nothing still asks") {
  for (const unsigned lag_ms : {0u, 1u, 50u})
    for (const unsigned stall_ms : {20u, 60u, 100u, 400u, 2000u}) {
      desk d;
      d.answer = "I do not know ";
      REQUIRE(d.plug_in());
      CHECK(d.dtr(true) == ending::done);
      echoing port{.board = &d, .lag = lag_ms * ticks_per_ms, .packet = 64};
      d.text.add("Type lamp on\n");
      port.run(150);
      d.text.add("lamp on\n");
      d.host.idle(stall_ms * ticks_per_ms);
      d.run(d.read_lines());
      d.host.idle(1500 * ticks_per_ms); // it is not taken for no answer either
      port.run(1000);
      CHECK(d.lines.empty());
      CHECK(port.seen.contains("\x01\x02"));
      CHECK(port.seen.ends_with(echo_text));
      CHECK(port.back.empty());
      CHECK_EQ(d.wrong(), "");
    }
}

TEST_CASE("usb-device typing: each opening of a port that echoes is told, with the cure") {
  desk d;
  d.run(d.read_lines());
  REQUIRE(d.plug_in());
  for (unsigned n = 0; n < 3; ++n) {
    CHECK(d.dtr(true) == ending::done);
    echoing cat{.board = &d, .lag = 0, .packet = 64};
    cat.run(400);
    CHECK_EQ(cat.seen, "\x01\x02" + std::string(echo_text));
    CHECK(d.type("lamp on\n"));
    if (n != 1) // beside the open one, or anew
      CHECK(d.dtr(false) == ending::done);
  }
  CHECK(d.lines.empty());
}

TEST_CASE("usb-device typing: its own words before the cure are no command after it") {
  // The terminal's echo comes until `stty -echo`, whose opening asks again.
  desk d;
  d.run(d.read_lines());
  REQUIRE(d.plug_in());
  CHECK(d.dtr(true) == ending::done);
  echoing port{.board = &d, .lag = 5 * ticks_per_ms, .packet = 64};
  port.run(300);
  d.text.add("lamp on\n");
  port.run(3);
  CHECK(!port.back.empty());
  CHECK(d.dtr(true) == ending::done);
  std::string rest;
  for (const auto& one : port.back)
    rest.push_back(one.what);
  CHECK(d.type(rest));
  CHECK_EQ(d.read(250), "\x01\x02" + std::string(lost_text));
  CHECK(d.type("fan on\r"));
  CHECK_EQ(d.read(5), "fan on\r\n");
  CHECK(d.lines == all{"fan on"});
}

TEST_CASE("usb-device typing: an echo in the packet that came before the closing gives nothing") {
  desk d;
  moment work;
  d.run(read_and_compute(d, work));
  REQUIRE(d.plug_in());
  (void)d.open_terminal();
  CHECK(d.type("go\r"));
  CHECK(d.dtr(false) == ending::done);
  d.also = nullptr; // the program computes: it polls the device, as `say` does, and no more
  CHECK(d.dtr(true) == ending::done);
  (void)d.read(150);
  CHECK(d.type("^A^Blamp on\r\n"));
  CHECK(d.dtr(false) == ending::done);
  desk& same = d;
  d.also = [&same] {
    if (same.keys.serve(same.text, same.chip))
      same.device.poll();
    (void)same.keys.resume();
  };
  work.end();
  (void)d.open_terminal();
  CHECK(d.type("on\r"));
  CHECK(d.lines == (all{"go", "on"}));
}

// --- time -----------------------------------------------------------------------------------

TEST_CASE("usb-device typing: a program that computes without a poll obeys nothing that is old") {
  for (const std::size_t packet : {1u, 64u}) {
    desk d;
    moment work;
    d.run(read_and_compute(d, work));
    REQUIRE(d.plug_in());
    (void)d.open_terminal();
    CHECK(d.type("go\r"));
    (void)d.read(2);
    d.stuck = true;
    // One packet, or two, goes into the controller; the computer holds the rest.
    std::string_view left = "heater on\rlamp on\r";
    while (!left.empty() &&
           d.host.out(2, std::as_bytes(std::span(left.substr(0, packet)))) == desk::answer_ack)
      left.remove_prefix(std::min(packet, left.size()));
    d.host.idle(20'000 * ticks_per_ms);
    d.stuck = false;
    work.end();
    CHECK(d.type(left, packet));
    CHECK_EQ(d.read(100), lost_text);
    CHECK(d.type("fan on\r"));
    CHECK_EQ(d.read(5), "fan on\r\n");
    CHECK(d.lines == (all{"go", "fan on"}));
  }
}

TEST_CASE("usb-device typing: a computer that sleeps in a line or in the question wakes to both") {
  desk d;
  d.run(d.read_lines());
  REQUIRE(d.plug_in());
  CHECK(d.dtr(true) == ending::done);
  CHECK_EQ(d.read(110), "\x01\x02");
  const auto sleep = [&d] {
    d.cable.frames(false);
    d.host.idle(8000 * ticks_per_ms);
    CHECK(d.device.asleep());
    d.cable.frames(true);
    d.host.idle(2 * ticks_per_ms);
    CHECK(!d.device.asleep());
  };
  sleep();
  CHECK(d.type("^A", 1)); // the answer, late by that sleep
  CHECK(d.type("^Blamp on\r\n", 1));
  CHECK_EQ(d.read(20), echo_text);
  CHECK(d.lines.empty());
  CHECK(d.dtr(false) == ending::done);
  (void)d.open_terminal();
  CHECK(d.type("lamp ", 1));
  sleep();
  CHECK(d.type("on\r", 1));
  CHECK(d.lines == all{"lamp on"});
}

TEST_CASE("usb-device typing: a halt that is cleared while something waits loses nothing of it") {
  desk d;
  moment work;
  d.run(read_and_compute(d, work));
  REQUIRE(d.plug_in());
  (void)d.open_terminal();
  CHECK(d.type("go\r"));
  CHECK(d.type(std::string(60, 'x') + "\r"));
  CHECK(d.type("lamp")); // the first is here, this one waits in the controller, or so does the next
  (void)d.type(" on\r", 1, 5);
  CHECK(d.host.control(vtr::usb::clear_halt(0x02)).end == ending::done);
  work.end();
  (void)d.read(600);
  CHECK(d.type("\ron\r", 1));
  (void)d.read(300);
  REQUIRE(d.lines.size() >= 3);
  CHECK_EQ(d.lines[1], std::string(60, 'x'));
  CHECK(d.lines[2].starts_with("lamp"));
  CHECK_EQ(d.lines.back(), "on");
  CHECK_EQ(d.wrong(), "");
}

// --- keys -----------------------------------------------------------------------------------

TEST_CASE("usb-device typing: Backspace takes one byte of what is no UTF-8") {
  desk d;
  REQUIRE(d.ready());
  CHECK(d.type("15\xb0\x7f\r", 1));            // a degree sign of Latin-1
  CHECK(d.type("f\x81\x94\x84\x7f\r", 1));     // three letters of code page 850
  CHECK(d.type("\xc3\xa4\x84\x7f\r", 1));      // one more than its first byte says
  CHECK(d.type("a\xe2\x82\x7f\r", 1));         // a character that is not complete
  CHECK(d.type("a\xf0\x9f\x98\x80\x7f\r", 1)); // one of four
  CHECK(d.lines == (all{"15", "f\x81\x94", "\xc3\xa4", "a", "a"}));
}

TEST_CASE("usb-device typing: nothing of an escape sequence stays, and what follows Esc does") {
  desk d;
  REQUIRE(d.ready());
  CHECK(d.type("\x1b[[Aon\r\x1b]0;title\x07on\r\x1b]0;title\x1b\\on\r\x1b[200~on\x1b[201~\r"sv, 1));
  CHECK(d.lines == (all{"on", "on", "on", "on"}));
  d.lines.clear();
  CHECK(d.type("\x1b"));
  d.host.idle(60 * ticks_per_ms);
  CHECK(d.type("Open\r"));
  CHECK(d.lines == all{"Open"});
}

// --- tasks ----------------------------------------------------------------------------------

namespace {

vtr::task<void> await_twice(desk& d) {
  auto read = d.keys.read_line();
  for (unsigned n = 0; n < 2; ++n) {
    const auto line = co_await read;
    d.lines.emplace_back(line.view());
  }
}
vtr::task<void> read_until(desk& d, vtr::io::cancel_token stop, bool& stopped) {
  stopped = !(co_await d.keys.read_line(stop)).has_value();
}

} // namespace

TEST_CASE("usb-device typing: a read that is awaited again waits for another line") {
  desk d;
  d.run(await_twice(d));
  REQUIRE(d.plug_in());
  (void)d.open_terminal();
  CHECK(d.type("one\r"));
  CHECK(d.lines == all{"one"});
  CHECK(d.type("two\r"));
  CHECK(d.lines == (all{"one", "two"}));
}

TEST_CASE("usb-device typing: a read that was stopped leaves its place before its task goes on") {
  desk d;
  vtr::io::cancel_source stop;
  bool stopped = false;
  auto first = read_until(d, stop.token(), stopped);
  first.handle().resume();
  stop.request_cancel();
  d.run(d.read_lines());
  CHECK(!stopped);
  REQUIRE(d.plug_in());
  CHECK(stopped);
  (void)d.open_terminal();
  CHECK(d.type("on\r"));
  CHECK(d.lines == all{"on"});
}

TEST_CASE("usb-device typing: a task that ends while others wait to go on is forgotten") {
  desk d;
  vtr::io::cancel_source stop;
  bool stopped[3] = {};
  vtr::task<void> tasks[3];
  for (unsigned n = 0; n < 3; ++n) {
    tasks[n] = read_until(d, stop.token(), stopped[n]);
    tasks[n].handle().resume();
    if (n == 0)
      stop.request_cancel();
  }
  tasks[0] = {};
  REQUIRE(d.plug_in());
  CHECK(!stopped[0]);
  CHECK(stopped[1]);
  CHECK(stopped[2]);
}
