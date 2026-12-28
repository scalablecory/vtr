// usb_device::typing and what the board itself has said: an echo that is switched on while the port
// is open, of which no event tells, sends it back. None of it may reach the program, and nothing
// may go in circles. And what somebody types is given all the same, when it is the same words.
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vtr/testing/testing.hpp>

#include "usb_device_desk.hpp"

using namespace usb_device_tests;

namespace {

// The port has been open and heard for a while; now its echo is on, and nobody types.
struct echo_comes_on {
  desk d{};
  std::string seen{};
  std::uint64_t sent_back = 0;

  bool ready(vtr::task<void> program) {
    d.run(std::move(program));
    return d.plug_in() && d.open_terminal() == "\x01\x02";
  }
  void run(unsigned ms, std::uint64_t lag = 1, std::size_t packet = 64, bool shows = true) {
    echoing port{.board = &d, .lag = lag * ticks_per_ms, .packet = packet, .shows = shows};
    port.run(ms);
    seen += port.seen;
    sent_back += port.sent_back;
  }
};

vtr::task<void> key_then_lines(desk& d) {
  d.pressed.push_back(co_await d.keys.read());
  co_await d.read_lines();
}

} // namespace

TEST_CASE("usb-device typing: an echo that comes on in an open port gives no command, no circle") {
  for (const std::uint64_t lag : {0u, 1u, 30u, 90u})
    for (const std::size_t packet : {std::size_t{1}, std::size_t{7}, std::size_t{64}})
      for (const bool shows : {true, false})
        for (const std::string_view said : {
                 std::string_view("the lamp is on\n"),
                 std::string_view("\n"),
                 std::string_view("y\n"),
                 std::string_view("one\ntwo\nthree\n"),
                 std::string_view("\x1b[32mgreen\x1b[0m\ttab \x7f\n"),
                 std::string_view("a line that is longer than one packet, whose end comes in the "
                                  "second: lamp on\n"),
             }) {
          echo_comes_on s;
          s.d.answer = "I do not know ";
          REQUIRE(s.ready(s.d.read_lines()));
          s.d.text.add(said);
          s.run(1500, lag, packet, shows);
          CHECK(s.d.lines.empty());
          CHECK(s.seen.ends_with(echo_text));
          CHECK(s.sent_back < 700); // the text, the question and the notice, once each
          CHECK_EQ(s.d.wrong(), "");
        }
}

TEST_CASE("usb-device typing: nor does it press a key") {
  for (const std::size_t packet : {std::size_t{1}, std::size_t{7}, std::size_t{64}}) {
    echo_comes_on s;
    REQUIRE(s.ready(s.d.read_keys()));
    s.d.text.add("press y to erase it, or n\n");
    s.run(1000, 1, packet);
    CHECK_EQ(s.d.pressed, "");
    CHECK(s.seen.ends_with(echo_text));
  }
}

TEST_CASE("usb-device typing: a line that is typed into such a port is given once") {
  echo_comes_on s;
  REQUIRE(s.ready(s.d.read_lines()));
  REQUIRE(s.d.type("lamp on\r"));
  s.run(1000); // it was shown, and that comes back
  CHECK(s.d.lines == all{"lamp on"});
  CHECK(s.seen.ends_with(echo_text));
}

TEST_CASE("usb-device typing: what the board says behind a half-typed line does not end it") {
  echo_comes_on s;
  REQUIRE(s.ready(s.d.read_lines()));
  REQUIRE(s.d.type("lamp ", 1));
  (void)s.d.read(400);
  s.d.text.add("off\n");
  s.run(1000);
  CHECK(s.d.lines.empty());
  CHECK(s.seen.ends_with(echo_text));
}

TEST_CASE("usb-device typing: nor do words come back that are not kept any more") {
  // A program that says more than is kept, so that a note tells of what is missing.
  echo_comes_on s;
  REQUIRE(s.ready(s.d.read_lines()));
  for (unsigned n = 0; n < 60; ++n)
    s.d.text.add("lamp on " + std::to_string(n) + "\n");
  s.run(1500);
  CHECK(s.d.lines.empty());
  CHECK(s.seen.contains("characters are missing here]"));
  CHECK(s.seen.ends_with(echo_text));
}

TEST_CASE("usb-device typing: a program that computed while the echo came obeys none of it") {
  echo_comes_on s;
  REQUIRE(s.ready(s.d.read_lines()));
  s.d.text.add("the lamp is on\n");
  REQUIRE(s.d.read(2) == "the lamp is on\r\n");
  s.d.stuck = true;
  REQUIRE(s.d.type("the lamp is on\r\n\r\n"));
  s.d.host.idle(3000 * ticks_per_ms);
  s.d.stuck = false;
  s.run(1000);
  // The question goes out into a port that echoes, and its answer shows what the line was.
  CHECK(s.d.lines.empty());
  CHECK(s.seen.ends_with(echo_text));
}

TEST_CASE("usb-device typing: a program beside an open terminal that switches the echo on") {
  echo_comes_on s;
  REQUIRE(s.ready(s.d.read_lines()));
  (void)s.d.dtr(true); // stty opens the port too
  s.run(400);
  // Before the board has said a word the question has found it.
  CHECK(s.seen.ends_with(echo_text));
  s.d.text.add("the lamp is on\n");
  s.run(500);
  CHECK(s.d.lines.empty());
}

TEST_CASE("usb-device typing: the board's own sentence is given when somebody types it") {
  desk d;
  REQUIRE(d.ready());
  d.text.add("lamp on\n");
  CHECK_EQ(d.read(5), "lamp on\r\n");
  REQUIRE(d.type("lamp on\r\n"));
  // The line waits for the answer to the question, and is given when there is none.
  CHECK_EQ(d.read(90), "\x01\x02");
  CHECK(d.lines.empty());
  CHECK_EQ(d.read(60), "lamp on\r\n");
  CHECK(d.lines == all{"lamp on"});
  // When some time has passed it is not asked for.
  (void)d.read(600);
  REQUIRE(d.type("lamp on\r\n"));
  CHECK_EQ(d.read(2), "lamp on\r\n");
  CHECK_EQ(d.lines.size(), 2u);
  // Nor when it is another line.
  REQUIRE(d.type("lamp off\r\n"));
  CHECK_EQ(d.read(2), "lamp off\r\n");
  CHECK_EQ(d.lines.size(), 3u);
}

TEST_CASE("usb-device typing: a line end that the board never sends shows that a line was typed") {
  // Enter in a terminal, and a script.
  for (const std::string_view end : {std::string_view("\r"), std::string_view("\n")}) {
    desk d;
    REQUIRE(d.ready());
    d.text.add("lamp on\n");
    CHECK_EQ(d.read(5), "lamp on\r\n");
    REQUIRE(d.type("lamp on" + std::string(end)));
    CHECK_EQ(d.read(25), "lamp on\r\n"); // and nothing is asked
    CHECK(d.lines == all{"lamp on"});
    // A hundred of them at once.
    std::string much;
    for (unsigned n = 0; n < 100; ++n)
      much += "step" + std::string(end);
    std::string seen;
    for (std::string_view left = much; !left.empty(); seen += d.take_one()) {
      const std::string_view part = left.substr(0, 64);
      if (d.host.out(2, std::as_bytes(std::span(part))) == desk::answer_ack)
        left.remove_prefix(part.size());
    }
    (void)d.read(50);
    CHECK_EQ(d.lines.size(), 101u);
    CHECK_EQ(d.lines.back(), "step");
  }
}

TEST_CASE("usb-device typing: a key right after a text comes a moment later") {
  desk d;
  d.run(d.read_keys());
  REQUIRE(d.plug_in());
  (void)d.open_terminal();
  d.text.add("press y\n");
  CHECK_EQ(d.read(5), "press y\r\n");
  REQUIRE(d.type("y"));
  (void)d.read(10);
  CHECK_EQ(d.pressed, "");
  CHECK_EQ(d.read(20), ""); // no question for a key
  CHECK_EQ(d.pressed, "y");
  (void)d.read(600);
  REQUIRE(d.type("n"));
  (void)d.read(1);
  CHECK_EQ(d.pressed, "yn");
}

TEST_CASE("usb-device typing: a part of the question's echo is no key when the port closes") {
  for (const std::string_view part : {std::string_view("^"), std::string_view("^A"),
                                      std::string_view("^A^"), std::string_view("\x01")}) {
    desk d;
    d.run(d.read_keys());
    REQUIRE(d.plug_in());
    CHECK_EQ(d.open_and_read(110), "\x01\x02");
    REQUIRE(d.type(part));
    (void)d.dtr(false);
    (void)d.read(300);
    CHECK_EQ(d.pressed, "");
    // It is a key when somebody types it.
    (void)d.open_terminal();
    REQUIRE(d.type(part, 1));
    (void)d.read(50);
    CHECK_EQ(d.pressed, part);
  }
}

TEST_CASE("usb-device typing: an opening ends what is too old, and its lines are given") {
  desk d;
  moment work;
  d.run(read_and_compute(d, work));
  REQUIRE(d.plug_in());
  (void)d.open_terminal();
  REQUIRE(d.type("go\r"));
  (void)d.read(5);
  REQUIRE(d.lines.size() == 1);
  d.stuck = true;
  REQUIRE(d.type("heater on\r"));
  d.host.idle(6000 * ticks_per_ms);
  d.stuck = false;
  work.end();
  d.host.idle(1 * ticks_per_ms);
  REQUIRE(d.dtr(false) == ending::done);
  REQUIRE(d.dtr(true) == ending::done);
  REQUIRE(d.type("lamp on\r"));
  (void)d.read(400);
  CHECK(d.lines == all{"go", "lamp on"});
}

TEST_CASE("usb-device typing: an echo before the first read is no loss in a later opening") {
  desk d;
  d.text.add("booting\n");
  REQUIRE(d.plug_in());
  REQUIRE(d.dtr(true) == ending::done);
  echoing port{.board = &d, .lag = 0, .packet = 64};
  port.run(300);
  REQUIRE(port.sent_back != 0u);
  REQUIRE(d.dtr(false) == ending::done);
  d.run(d.read_lines());
  CHECK_EQ(d.open_terminal(), "\x01\x02");
  REQUIRE(d.type("lamp on\r"));
  CHECK_EQ(d.read(10), "lamp on\r\n");
}

TEST_CASE("usb-device typing: what waited while another task computed for long is old") {
  for (const bool computed : {true, false}) {
    desk d;
    REQUIRE(d.ready());
    (void)d.read(10);
    d.stuck = true;
    REQUIRE(d.type("heater on\r"));
    d.host.idle(6000 * ticks_per_ms);
    d.stuck = false;
    d.rested = !computed; // one that slept was woken by the line itself
    const std::string seen = d.read(100);
    CHECK_EQ(d.lines.size(), computed ? 0u : 1u);
    CHECK_EQ(seen, computed ? lost_text : std::string_view("heater on\r\n"));
    (void)d.read(100);
    REQUIRE(d.type("heater off\r"));
    (void)d.read(5);
    CHECK_EQ(d.lines.back(), "heater off");
  }
}

TEST_CASE("usb-device typing: a key and a line right behind a text are read in turn") {
  desk d;
  d.run(key_then_lines(d));
  REQUIRE(d.plug_in());
  (void)d.open_terminal();
  d.text.add("press y, and then type a line\n");
  (void)d.read(5);
  REQUIRE(d.type("ylamp on\r"));
  (void)d.read(5);
  CHECK_EQ(d.pressed, "y");
  CHECK(d.lines == all{"lamp on"});
}
