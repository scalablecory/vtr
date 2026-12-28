// usb_device::typing as it is used: a script that sends its lines at any speed gets each of them
// heard, and an echo that is switched on in an open port ends after some lines. Then what an
// opening, a closed port and a program that computes do to a key and to a line.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/testing/testing.hpp>

#include "usb_device_desk.hpp"

using namespace usb_device_tests;

namespace {

unsigned count(std::string_view in, std::string_view what) {
  unsigned n = 0;
  for (auto at = in.find(what); at != in.npos; at = in.find(what, at + what.size()))
    ++n;
  return n;
}
constexpr std::string_view question = "\x01\x02";

// A program that answers each line, and a script that writes and reads. Its port may send back
// what the board says, as Linux does it.
struct script : desk {
  std::string says = "23.5\n";
  std::string out{}, seen{}; // what is to be sent, and what came
  std::size_t sent = 0;      // of `out`
  bool echo = false;

  vtr::task<void> answer_all() {
    for (;;) {
      const auto line = co_await keys.read_line();
      lines.emplace_back(line.view());
      text.add(says);
    }
  }
  void go(unsigned ms) {
    for (const std::uint64_t end = cable.now() + ms * ticks_per_ms; cable.now() < end;) {
      for (const char c : take_one()) {
        seen.push_back(c);
        if (!echo)
          continue;
        if (c == '\r' || c == '\n')
          out += "\r\n";
        else if (static_cast<unsigned char>(c) < ' ')
          (out += '^') += static_cast<char>(c ^ 0x40);
        else
          out += c;
      }
      const std::string_view part = std::string_view(out).substr(sent, 64);
      if (!part.empty() && host.out(2, std::as_bytes(std::span(part))) == answer_ack)
        sent += part.size();
      host.idle(250 * ticks_per_us);
    }
  }
  bool begin() {
    run(answer_all());
    const bool open = plug_in() && dtr(true) == ending::done;
    go(300);
    seen.clear();
    return open;
  }
};

} // namespace

TEST_CASE("usb-device typing: a script that asks the same again and again is heard each time") {
  for (const std::string_view end : {std::string_view("\r\n"), std::string_view("\n")})
    for (const unsigned every : {10u, 20u, 50u, 100u}) {
      script s;
      REQUIRE(s.begin());
      for (unsigned n = 0; n < 60; ++n) {
        s.out += "temperature";
        s.out += end;
        s.go(every);
      }
      s.go(500);
      CHECK_EQ(s.lines.size(), 60u);
      CHECK_EQ(count(s.seen, "23.5\r\n"), 60u);
      CHECK_EQ(count(s.seen, "["), 0u); // no notice
      // One of those lines in a second are few or many: the question goes out once in it at most.
      CHECK(count(s.seen, question) <= (every < 34 ? 1 + 60 * every / 1000 : 0u));
      CHECK_EQ(s.wrong(), "");
    }
}

TEST_CASE("usb-device typing: two hundred lines at once are all heard") {
  for (const std::string_view end :
       {std::string_view("\r\n"), std::string_view("\n"), std::string_view("\r")}) {
    script s;
    s.says = "ok\n";
    REQUIRE(s.begin());
    all want;
    for (unsigned n = 0; n < 200; ++n) {
      want.push_back("G1 X" + std::to_string(n) + " Y10");
      s.out += want.back();
      s.out += end;
    }
    s.go(3000);
    CHECK(s.lines == want);
    CHECK_EQ(count(s.seen, "["), 0u);
    CHECK(count(s.seen, question) <= 1);
  }
}

TEST_CASE("usb-device typing: a script that waits for each answer waits for one question at most") {
  script s;
  REQUIRE(s.begin());
  const std::uint64_t from = s.cable.now();
  for (unsigned n = 1; n <= 50; ++n) {
    s.out += "temperature\r\n";
    for (unsigned ms = 0; ms < 1000 && count(s.seen, "23.5\r\n") < n; ++ms)
      s.go(1);
  }
  CHECK_EQ(s.lines.size(), 50u);
  CHECK(s.cable.now() - from < 300 * ticks_per_ms);
  CHECK(count(s.seen, question) <= 1);
}

TEST_CASE("usb-device typing: a question goes out once in a second, however many lines come") {
  script s;
  REQUIRE(s.begin());
  for (unsigned n = 0; n < 400; ++n) {
    s.out += "step\n";
    s.go(10);
  }
  s.go(500);
  CHECK_EQ(s.lines.size(), 400u);
  const unsigned asked = count(s.seen, question);
  CHECK(asked >= 2 && asked <= 4);

  // Also when more come in a second than a byte counts.
  script fast;
  REQUIRE(fast.begin());
  for (unsigned n = 0; n < 900; ++n)
    fast.out += "a\n";
  const std::uint64_t from = fast.cable.now();
  while (fast.lines.size() < 900 && fast.cable.now() - from < 5000 * ticks_per_ms)
    fast.go(1);
  CHECK_EQ(fast.lines.size(), 900u);
  CHECK(fast.cable.now() - from < 900 * ticks_per_ms); // else it crosses nothing
  CHECK_EQ(count(fast.seen, question), 1u);
}

TEST_CASE("usb-device typing: an echo that comes on in an open port ends after some lines") {
  for (const std::string_view says : {std::string_view("type lamp on\n"), std::string_view("\n")}) {
    script s;
    s.says = says;
    REQUIRE(s.begin());
    s.echo = true; // and nothing tells the board
    s.text.add("lamp on\n");
    s.go(3000);
    CHECK(!s.lines.empty()); // typing.hpp names it: here it is
    CHECK(s.lines.size() < 200);
    CHECK_EQ(count(s.seen, "[this port sends back"), 1u);
    const std::size_t heard = s.lines.size(), came = s.seen.size();
    s.text.add("lamp on\n");
    s.go(3000);
    CHECK_EQ(s.lines.size(), heard);
    CHECK(s.seen.size() - came < 100); // nothing goes round any more
  }
}

TEST_CASE("usb-device typing: nor does it begin when the port is opened once more with it") {
  script s;
  REQUIRE(s.begin());
  REQUIRE(s.dtr(true) == ending::done); // stty opens the port too
  s.echo = true;
  s.go(400);
  CHECK_EQ(count(s.seen, "[this port sends back"), 1u);
  s.text.add("lamp on\n");
  s.go(1000);
  CHECK(s.lines.empty());
}

TEST_CASE("usb-device typing: a part of the question's echo is no key when the port closes") {
  for (const std::string_view part : {std::string_view("^"), std::string_view("^A"),
                                      std::string_view("^A^"), std::string_view("\x01")}) {
    desk d;
    d.run(d.read_keys());
    REQUIRE(d.plug_in());
    CHECK_EQ(d.open_and_read(110), question);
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

TEST_CASE("usb-device typing: a line whose CR came before the first read has no second end") {
  desk d;
  REQUIRE(d.plug_in());
  (void)d.open_terminal();
  REQUIRE(d.type("early\r"));
  d.run(d.read_lines());
  REQUIRE(d.type("\nlamp on\r\n"));
  (void)d.read(400);
  CHECK(d.lines == all{"lamp on"});
}

TEST_CASE("usb-device typing: what a port sent back is no line when the next opening ends that") {
  // The first read finds a port that sends back what it gets, and `stty -echo` opens it before the
  // question is answered. What was on its way comes behind that.
  desk d;
  REQUIRE(d.plug_in());
  (void)d.open_and_read(150);
  d.text.add("lamp on\n");
  (void)d.read(5);
  d.run(d.read_lines());
  REQUIRE(d.type("lamp on\r\n\r\n"));
  REQUIRE(d.dtr(true) == ending::done);
  (void)d.read(400);
  CHECK(d.lines.empty());
  REQUIRE(d.type("lamp off\r"));
  (void)d.read(5);
  CHECK(d.lines == all{"lamp off"});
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
  CHECK_EQ(d.open_terminal(), question);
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
    if (!computed) // one that slept was woken by the line itself
      d.keys.rested(d.clock.now());
    const std::string seen = d.read(100);
    CHECK_EQ(d.lines.size(), computed ? 0u : 1u);
    CHECK_EQ(seen, computed ? lost_text : std::string_view("heater on\r\n"));
    (void)d.read(100);
    REQUIRE(d.type("heater off\r"));
    (void)d.read(5);
    CHECK_EQ(d.lines.back(), "heater off");
  }
}
