// serial::port: which lines it gives and which it drops, for each reason that port.hpp lists, where
// a flaw of the UART lies, what a stop and a cancellation do to a task that waits, and random
// streams against a plain model that knows the whole stream.
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/serial/port.hpp>
#include <vtr/serial/testing/contract.hpp>
#include <vtr/serial/testing/sim_receiver.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

#include "../fuzz/serial_port_check.hpp"

using vtr::serial::flaw;
using vtr::time::milliseconds;
using vtr::time::seconds;
using lines = std::vector<std::string>;

namespace {

struct hand_clock {
  vtr::time::instant at = vtr::time::instant{} + seconds(5);
  [[nodiscard]] vtr::time::instant now() const noexcept { return at; }
};

// A port that a task reads line by line.
template <std::size_t Characters = 64>
struct bench {
  hand_clock clock{};
  vtr::serial::testing::sim_receiver wire{};
  vtr::serial::port<vtr::serial::testing::sim_receiver&, Characters> port{clock, wire};
  lines got{};
  bool closed = false, stopped = false;

  explicit bench(bool settled = true, vtr::serial::line_rules rules = {},
                 std::uint32_t baud = 115'200) {
    wire.depth = 4096;
    wire.rate = baud;
    port.start(rules);
    if (settled) {
      clock.at += vtr::serial::line_pause(baud);
      (void)port.poll();
    }
  }
  vtr::task<void> read(std::size_t room_size) {
    std::array<char, 128> room{};
    try {
      for (;;) {
        const std::string_view line = co_await port.read_line(std::span(room).first(room_size));
        got.emplace_back(line);
        for (std::size_t behind = room_size; behind < room.size(); ++behind)
          CHECK(room[behind] == '\0');
      }
    } catch (const vtr::state_conflict& why) {
      closed = why.is(vtr::errc::closed);
    }
  }
  vtr::task<void> read_until(vtr::io::cancel_token stop) {
    std::array<char, 128> room{};
    for (;;) {
      const std::optional<std::string_view> line = co_await port.read_line(room, stop);
      if (!line)
        break;
      got.emplace_back(*line);
    }
    stopped = true;
  }
  void reads(std::size_t room_size = 128) { vtr::start_detached(read(room_size)); }
  // Polls until the port has nothing more to do, and gives the lines read since the last time.
  lines take() {
    for (unsigned polls = 0; port.poll(); ++polls)
      REQUIRE(polls < 1000);
    return std::exchange(got, {});
  }
  // `text` at the wire's speed, taken in one look at its end.
  lines sends(std::string_view text) {
    for (const char c : text) {
      clock.at += vtr::serial::testing::character_time(wire.rate);
      wire.arrives({c});
    }
    return take();
  }
  // The same, with a look at each character, and between two when the port wants one.
  lines sends_slowly(std::string_view text) {
    lines all;
    for (const char c : text) {
      silence(vtr::serial::testing::character_time(wire.rate));
      wire.arrives({c});
      for (std::string& line : take())
        all.push_back(std::move(line));
    }
    return all;
  }
  // Nothing comes for so long, and the loop looks when the port wants it.
  void silence(vtr::time::duration time) {
    const vtr::time::instant until = clock.at + time;
    while (port.next_deadline() <= until) {
      REQUIRE(port.next_deadline() > clock.at);
      clock.at = port.next_deadline();
      (void)port.poll();
    }
    clock.at = until;
  }
};

} // namespace

TEST_CASE("serial port: lines end in CR, LF or both, and an empty one is none") {
  bench on;
  on.reads();
  CHECK(on.sends("one\rtwo\nthree\r\nfour\r\n\r\n\n\rfive\n") ==
        lines{"one", "two", "three", "four", "five"});
  CHECK(on.sends("half").empty());
  CHECK(on.sends(" and half\r") == lines{"half and half"});
  CHECK(on.sends("\n").empty()); // the LF of that CR
  CHECK(on.sends("\nsix\n") == lines{"six"});
  CHECK(on.port.stats().lines == 7);
  CHECK(on.port.stats().dropped() == 0);
  on.port.stop();
}

TEST_CASE("serial port: a line that had begun when the port was started is dropped") {
  bench on(false);
  on.reads();
  CHECK(on.port.next_deadline() == on.clock.at + milliseconds(100));
  CHECK(on.sends("5 kg\n12.5 kg\n") == lines{"12.5 kg"}); // of "112.5 kg", say
  CHECK(on.port.stats().cut == 1);
  CHECK(on.port.next_deadline() == vtr::time::instant::max());

  bench end(false); // only the end of it came: the next one is whole
  end.reads();
  CHECK(end.sends("\r\n12.5 kg\n") == lines{"12.5 kg"});
  CHECK(end.port.stats().dropped() == 0);

  bench silent;
  silent.reads();
  CHECK(silent.port.next_deadline() == vtr::time::instant::max());
  CHECK(silent.sends("12.5 kg\n") == lines{"12.5 kg"});
  CHECK(silent.port.stats().dropped() == 0);
  for (auto* each : {&on, &end, &silent})
    each->port.stop();
}

TEST_CASE("serial port: what was held before the first look had come before the line was silent") {
  bench on(false);
  on.reads();
  on.wire.arrive_together("5 kg\n12.5 kg\n");
  on.clock.at += seconds(3); // the loop was busy
  CHECK(on.take() == lines{"12.5 kg"});
  CHECK(on.port.stats().cut == 1);
  on.port.stop();
}

TEST_CASE("serial port: a damaged character costs its line alone") {
  bench on;
  on.reads();
  on.wire.arrive_together("one\ntw");
  on.wire.arrives({'o', flaw::damaged});
  CHECK(on.sends("\nthree\n") == lines{"one", "three"});
  CHECK(on.port.stats().damaged == 1);
  // The line end itself was damaged: two lines are glued, and both go.
  on.wire.arrive_together("four");
  on.wire.arrives({'\n', flaw::damaged});
  CHECK(on.sends("five\nsix\n") == lines{"six"});
  CHECK(on.port.stats().damaged == 2);
  on.port.stop();
}

TEST_CASE("serial port: a BREAK drops the line it lies in, and what follows it to the line's end") {
  bench on;
  on.reads();
  on.wire.arrive_together("one\ntw");
  on.wire.arrives({0, flaw::line_break});
  CHECK(on.sends("o\nthree\n") == lines{"one", "three"});
  CHECK(on.port.stats().damaged == 1);
  on.port.stop();
}

TEST_CASE("serial port: a line with two flaws is counted once, and a line end behind one ends it") {
  bench on;
  on.reads();
  on.wire.arrives({'o', flaw::damaged});
  on.wire.arrives({'n', flaw::damaged});
  CHECK(on.sends("e\ntwo\n") == lines{"two"});
  CHECK(on.port.stats().damaged == 1);
  // The LF is not that of the CR: a line lies between them, of which nothing is left.
  on.wire.arrive_together("three\r");
  on.wire.arrives({'x', flaw::damaged});
  CHECK(on.sends("\nfour\n") == lines{"three", "four"});
  // A whole line that goes for a loss is counted beside the damaged one behind it.
  on.wire.arrive_together("five\nsi");
  on.wire.arrives({'x', flaw::damaged});
  on.wire.arrives({0, flaw::lost, false});
  CHECK(on.take().empty());
  CHECK(on.port.stats().damaged == 3);
  CHECK(on.port.stats().lost == 1);
  on.port.stop();
}

TEST_CASE("serial port: a loss whose place is known costs its line") {
  bench on;
  on.reads();
  on.wire.arrive_together("one\ntw");
  on.wire.arrives({'x', flaw::lost});
  CHECK(on.sends("\nthree\n") == lines{"one", "three"});
  CHECK(on.port.stats().lost == 1);
  on.port.stop();
}

TEST_CASE("serial port: a loss without a place costs every line that was taken with it") {
  bench on;
  on.reads();
  CHECK(on.sends("zero\non").empty() == false);
  on.wire.arrives({0, flaw::lost, false});
  CHECK(on.sends("e\ntwo\nthr").empty());
  CHECK(on.port.stats().lost == 1);
  CHECK(on.sends("ee\nfour\n") == lines{"four"});
  CHECK(on.port.stats().lost == 1);
  on.port.stop();
}

TEST_CASE("serial port: a UART whose memory overflows gives no glued line") {
  bench on;
  on.reads();
  on.wire.depth = 16;
  CHECK(on.sends("weight 12.5 kg\nweight 13.5 kg\nweight 14.5 kg\n").empty()); // 16 of 45 came
  CHECK(on.sends("weight 15.5 kg\n").empty()); // the rest of the second one, for all it knows
  CHECK(on.sends("weight 16.5 kg\n") == lines{"weight 16.5 kg"});
  CHECK(on.port.stats().lost == 1);
  on.port.stop();
}

TEST_CASE("serial port: lines wait for a loss that is told in a later look") {
  bench<1024> on;
  on.reads();
  std::string many;
  for (int i = 0; i < 40; ++i)
    many += "12345678\n";
  on.wire.arrive_together(many);
  on.wire.arrives({0, flaw::lost, false});
  CHECK(on.port.poll());
  CHECK(!on.wire.held.empty()); // more than one look takes
  CHECK(on.got.empty());        // 28 lines are here, and one of them may be glued
  CHECK(on.take().empty());
  CHECK(on.port.stats().lost == 1);
  on.port.stop();
}

TEST_CASE("serial port: a line longer than the caller's room is dropped, and the call waits on") {
  bench on;
  on.reads(4);
  CHECK(on.sends("1234\n12345\n567\n") == lines{"1234", "567"});
  CHECK(on.port.stats().too_long == 1);
  on.port.stop();
}

TEST_CASE("serial port: a line longer than the port's memory is dropped") {
  bench<16> on;
  on.reads();
  CHECK(on.sends("123456789012345\n") == lines{"123456789012345"});
  CHECK(on.sends("1234567890123456\n").empty()); // no room for its end
  CHECK(on.port.stats().too_long == 1);
  CHECK(on.sends(std::string(100, 'x') + "\nok\n") == lines{"ok"});
  CHECK(on.port.stats().too_long == 2);
  on.port.stop();
}

TEST_CASE("serial port: lines that nobody reads are kept while there is room, the oldest first") {
  bench<16> on;
  on.wire.arrive_together("one\ntwo\nthree\nfour\nfive\n");
  while (on.port.poll()) {
  }
  CHECK(on.port.stats().no_room == 2);
  on.reads();
  CHECK(on.got == lines{"one", "two", "three"});
  on.port.stop();
}

TEST_CASE("serial port: a line that stops in the middle is not put before the next one") {
  bench on;
  on.reads();
  CHECK(on.sends("12.").empty());
  CHECK(on.port.next_deadline() == on.clock.at + milliseconds(100));
  on.silence(milliseconds(98)); // and the next characters take less than one
  CHECK(on.sends("5\n") == lines{"12.5"});
  CHECK(on.port.next_deadline() == vtr::time::instant::max());
  CHECK(on.sends("12.").empty());
  on.silence(milliseconds(99));
  CHECK(on.port.stats().unfinished == 0);
  on.silence(milliseconds(1)); // it is told now, and not when something comes
  CHECK(on.port.stats().unfinished == 1);
  CHECK(on.port.next_deadline() == vtr::time::instant::max());
  CHECK(on.sends("14.5\n15.5\n") == lines{"15.5"}); // it cannot know that "14.5" is whole
  CHECK(on.port.stats().unfinished == 1);
  on.port.stop();
}

TEST_CASE("serial port: characters that a UART kept for a while make no pause in their line") {
  bench on(true, {}, 1'200); // as a PL011: it interrupts when nothing came for 32 bit times
  on.reads();
  on.wire.arrives({'1'});
  CHECK(on.take().empty());
  on.clock.at += milliseconds(99); // it holds the next ones since a moment after that
  on.wire.arrive_together("2.5");
  on.clock.at += milliseconds(1);
  CHECK(on.port.next_deadline() == on.clock.at);
  CHECK(on.take().empty());
  on.clock.at += seconds(1); // the loop is late, too
  on.wire.arrive_together(" kg\r\n");
  CHECK(on.take() == lines{"12.5 kg"});
  CHECK(on.port.stats().dropped() == 0);
  on.port.stop();
}

TEST_CASE("serial port: a fault at the end of a line costs the next one too, however late") {
  bench on;
  on.reads();
  on.wire.arrive_together("12.50 kg\r");
  on.wire.arrives({'\n', flaw::damaged}); // or the first character of the next line
  CHECK(on.take() == lines{"12.50 kg"});
  on.silence(seconds(3600));
  CHECK(on.sends("13.00 kg\r\n13.50 kg\r\n") == lines{"13.50 kg"});
  CHECK(on.port.stats().dropped() == 1);
  on.port.stop();
}

TEST_CASE("serial port: a cable that is out for a moment glues no two lines") {
  for (const auto out : {milliseconds(150), milliseconds(3500), milliseconds(60'000)}) {
    bench on(true, {}, 9'600);
    on.reads();
    CHECK(on.sends_slowly("12.50 kg\r\n1") == lines{"12.50 kg"});
    on.silence(out);
    CHECK(on.sends_slowly("7.25 kg\r\n27.50 kg\r\n") == lines{"27.50 kg"}); // of 27.25
    CHECK(on.port.stats().unfinished == 1);
    on.port.stop();
  }
}

TEST_CASE("serial port: a person at a terminal may think in the middle of a line") {
  bench on(true, {.pause = seconds(10)});
  on.reads();
  CHECK(on.sends("ho").empty());
  on.silence(seconds(9));
  CHECK(on.sends("me\r") == lines{"home"});
  CHECK(on.sends("ho").empty());
  on.silence(seconds(10));
  CHECK(on.port.stats().unfinished == 1);
  on.port.stop();

  bench short_one(true, {.pause = milliseconds(1)},
                  300); // no shorter than the characters lie apart
  short_one.reads();
  CHECK(short_one.sends_slowly("12.5\n") == lines{"12.5"});
  short_one.port.stop();
}

TEST_CASE("serial port: at a slow baud rate the rest of a line is one all the same") {
  using vtr::serial::line_pause;
  CHECK(line_pause(300) > milliseconds(140));
  CHECK(line_pause(300) < milliseconds(150));
  CHECK(line_pause(0) == line_pause(300)); // nobody knows it
  CHECK(line_pause(9'600) == milliseconds(100));
  for (const std::uint32_t baud : {300u, 600u, 1'200u}) {
    bench on(false, {}, baud); // started behind the 1 of 12.50
    on.reads();
    CHECK(on.sends_slowly("2.50 kg\r\n12.75 kg\r\n") == lines{"12.75 kg"});
    CHECK(on.port.stats().cut == 1);
    on.port.stop();
  }
}

TEST_CASE("serial port: a line that comes after a long silence is given") {
  bench button(true, {}, 9'600); // a scale that sends when a button is pressed
  button.reads();
  button.silence(seconds(3600));
  CHECK(button.sends_slowly("12.50 kg\r\n") == lines{"12.50 kg"});
  button.port.stop();
}

TEST_CASE("serial port: what came while it was stopped is lost, with the line that is on its way") {
  bench old;
  old.reads();
  old.port.stop();
  old.wire.arrive_together("10.00 kg\r\n11.00 kg\r\n"); // hours old, perhaps
  old.port.start();
  old.reads();
  CHECK(old.port.stats().lost == 1);
  CHECK(old.wire.held.empty());
  CHECK(old.sends("12.00 kg\r\n13.00 kg\r\n") == lines{"13.00 kg"});
  old.port.stop();

  bench full; // the UART overflows in the middle of a line, whose rest comes late
  full.reads();
  full.port.stop();
  full.wire.depth = 32;
  full.wire.arrive_together("10.00 kg\r\n11.00 kg\r\n12.00 kg\r\n13.00 kg\r\n2");
  full.port.start();
  full.reads();
  full.silence(seconds(1));
  CHECK(full.sends("4.50 kg\r\n25.00 kg\r\n") == lines{"25.00 kg"});
  CHECK(full.port.stats().lost == 1);
  CHECK(full.port.stats().dropped() == 1);
  full.port.stop();
}

TEST_CASE("serial port: stop ends the wait, keeps whole lines, and the next start begins anew") {
  bench on;
  on.wire.arrive_together("one\ntwo\nhal");
  while (on.port.poll()) {
  }
  on.port.stop();
  on.port.stop();
  CHECK(!on.wire.listening);
  on.reads();
  CHECK(on.got == lines{"one", "two"});
  CHECK(on.closed);

  on.got.clear();
  on.closed = false;
  on.port.start();
  on.port.start();
  CHECK(on.wire.listening);
  on.reads();
  CHECK(on.sends("f\nthree\n") == lines{"three"});
  CHECK(on.port.stats().cut == 1);
  CHECK(!on.closed);
  on.port.stop();
  CHECK(on.closed);
}

TEST_CASE("serial port: a token ends the wait and loses no line") {
  bench on;
  vtr::io::cancel_source stop;
  vtr::start_detached(on.read_until(stop.token()));
  CHECK(on.sends("one\ntw") == lines{"one"});
  stop.request_cancel();
  CHECK(!on.stopped); // the loop resumes it, not whoever asks
  CHECK(on.port.next_deadline() == vtr::time::instant{});
  CHECK(on.port.poll());
  CHECK(on.stopped);

  on.stopped = false; // it is asked already
  vtr::start_detached(on.read_until(stop.token()));
  CHECK(on.stopped);

  on.wire.arrive_together("o\n");
  while (on.port.poll()) {
  }
  on.reads();
  CHECK(on.got == lines{"two"});
  on.port.stop();
}

TEST_CASE("serial port: a UART that never runs empty holds the loop for a bounded time") {
  bench on;
  on.wire.never_empty = true;
  CHECK(on.port.poll());
  CHECK(on.port.stats().too_long == 1);
  on.port.stop();

  struct endless { // a line in each look at the longest, and none that is given
    unsigned taken = 0;
    std::uint32_t baud() const noexcept { return 115'200; }
    void listen(bool) noexcept {}
    std::optional<vtr::serial::character> take() noexcept {
      ++taken;
      return vtr::serial::character{'x'};
    }
  } broken;
  hand_clock clock;
  vtr::serial::port<endless&> port(clock, broken);
  port.start();
  CHECK(broken.taken <= 1000);
  broken.taken = 0;
  CHECK(port.poll());
  CHECK(broken.taken <= 1000); // 87 ms of a wire at that rate
  port.stop();
}

TEST_CASE("serial port: two tasks that wait are refused by a panic") {
  const auto [panicked, text] = vtr::testing::panics_with([] {
    bench on;
    on.reads();
    on.reads();
  });
  CHECK(panicked);
  CHECK(text.find("two tasks wait for a line") != text.npos);
}

namespace {

struct sim_rig {
  static constexpr std::size_t depth = 16;
  vtr::serial::testing::sim_receiver wire;
  vtr::serial::testing::sim_receiver& uart() { return wire; }
  void arrives(char c) { wire.arrives({c}); }
  void arrives_damaged(char c) { wire.arrives({c, flaw::damaged}); }
  void arrives_break() { wire.arrives({0, flaw::line_break}); }
  bool raised() { return wire.raised(); }
};

// One that says nothing of a loss, as a driver that forgot the flag.
struct silent_rig : sim_rig {
  struct silent {
    vtr::serial::testing::sim_receiver& wire;
    std::uint32_t baud() const noexcept { return wire.baud(); }
    void listen(bool on) noexcept { wire.listen(on); }
    std::optional<vtr::serial::character> take() noexcept {
      const auto got = wire.take();
      return got && !got->placed ? wire.take() : got;
    }
  } it{wire};
  silent& uart() { return it; }
};

// One that clears the flag with its old interrupts when somebody listens.
struct clearing_rig : sim_rig {
  struct clearing {
    vtr::serial::testing::sim_receiver& wire;
    std::uint32_t baud() const noexcept { return wire.baud(); }
    void listen(bool on) noexcept {
      wire.untold.clear();
      wire.listen(on);
    }
    std::optional<vtr::serial::character> take() noexcept { return wire.take(); }
  } it{wire};
  clearing& uart() { return it; }
};

// One that tells a loss before it gives the characters that it lies behind.
struct hasty_rig : sim_rig {
  struct hasty {
    vtr::serial::testing::sim_receiver& wire;
    std::uint32_t baud() const noexcept { return wire.baud(); }
    void listen(bool on) noexcept { wire.listen(on); }
    std::optional<vtr::serial::character> take() noexcept {
      if (wire.untold.empty())
        return wire.take();
      wire.untold.pop_front();
      return vtr::serial::character{0, flaw::lost, false};
    }
  } it{wire};
  hasty& uart() { return it; }
};

} // namespace

TEST_CASE("serial port: the simulated UART keeps what a receiver promises, and one that is silent "
          "about a loss, or tells it too early, does not") {
  CHECK_EQ(vtr::serial::testing::broken_promise<sim_rig>(), "");
  CHECK_EQ(vtr::serial::testing::broken_promise<silent_rig>(),
           "a fault while nobody listens is told");
  CHECK_EQ(vtr::serial::testing::detail::loss_broken<silent_rig>(1),
           "characters that are lost are told, once");
  CHECK_EQ(vtr::serial::testing::broken_promise<clearing_rig>(),
           "a fault while nobody listens is told");
  CHECK_EQ(vtr::serial::testing::broken_promise<hasty_rig>(),
           "a flaw without a place is told when the UART is empty");
}

TEST_CASE("serial port: random streams give the lines that a plain model gives") {
  std::uint64_t state = 0x2026'1227;
  const auto random = [&state] { // xorshift64
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return static_cast<std::uint8_t>(state >> 32);
  };
  std::size_t given = 0, dropped = 0;
  for (int round = 0; round < 3000; ++round) {
    constexpr std::string_view what =
        "0123456789012345.\n\n\n\n\n\r\r||||~abcdefghIIIOSSDEBL!?"; // the last 20 are faults
    std::vector<std::uint8_t> input(2 + random() * (round % 2 == 0 ? 4u : 1u) / 4u);
    const unsigned good = random() % 4u; // of 4 streams one has no fault
    for (std::uint8_t& each : input)
      each = static_cast<std::uint8_t>(what[random() % (what.size() - (good == 0 ? 20 : 0))]);
    const serial_port_check::verdict got = serial_port_check::check(input);
    CHECK_EQ(got.wrong, "");
    given += got.given;
    dropped += got.dropped;
  }
  CHECK(given > 10'000);
  CHECK(dropped > 5'000);
}

TEST_CASE(
    "serial port: what comes after a loss was told is trusted again, also in the same batch") {
  std::string text = "\x03~"; // at 115,200 baud, with a loop that stands still
  for (int line = 0; line < 31; ++line)
    text += "1234567\n";
  text += "123456\n"; // 255 characters, and the loss is the last that one look takes
  text += "!|66\n77\n|";
  const auto* bytes = reinterpret_cast<const std::uint8_t*>(text.data());
  const serial_port_check::verdict got = serial_port_check::check({bytes, text.size()});
  CHECK_EQ(got.wrong, "");
  CHECK_EQ(got.given, 1u); // "77": "66" may be the rest of what was lost
}

TEST_CASE("serial port: the model gives the lines that the port has to, in each bad moment") {
  struct moment {
    std::string_view input; // the first is the baud rate, 4 more for a UART that keeps some
    std::size_t given;
    std::string_view why;
  };
  constexpr std::array moments{
      moment{"\x05"
             "9g\n0123456789012345678901234567890\r\n0123456789012345678901234567890\r\n",
             3, "nothing is wrong, at 1,200 baud with a PL011"},
      moment{"\x01"
             "~12.50\n1g2.75\n|",
             2, "and with a loop that stands still"},
      moment{"\x02"
             "12.50\n12.75\n",
             2, "nothing is wrong"},
      moment{"\x02"
             "1Og12.50\nI7.25\n5\n",
             1, "the cable was out in a line"},
      moment{"\x06"
             "12.50\nOh13.00\nI13.25\n",
             2, "and between two, for a long time"},
      moment{"\x02"
             "1SS2.50\n12.75\n",
             1, "started in a line"},
      moment{std::string_view("\0"
                              "1SS2.50\n12.75\n",
                              15),
             1, "and at 300 baud"},
      moment{"\x02"
             "S10\n11\n2S4.50\n25.00\n",
             1, "characters waited at the start"},
      moment{"\x02"
             "10\n1e1|\n12\n",
             3, "a pause that a device may make"},
  };
  for (const auto& [input, given, why] : moments) {
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(input.data());
    const serial_port_check::verdict got = serial_port_check::check({bytes, input.size()});
    CHECK_EQ(got.wrong, "");
    if (got.given != given)
      CHECK_EQ(why, "");
  }
}

TEST_CASE("serial port: the comparison with the model finds a glued line") {
  // What a port gives that takes no notice of a loss.
  using serial_port_check::compare;
  constexpr std::string_view missing =
      "a good line is missing, or one that the model does not give is there";
  CHECK_EQ(compare({"ab", "abcd"}, {{"ab"}, {"ef"}}), missing);
  CHECK_EQ(compare({"ab"}, {{"ab"}, {"ef"}}), missing);
  CHECK_EQ(compare({"ab", "ef"}, {{"ab"}}), "a line that the model does not give");
  CHECK_EQ(compare({"ab"}, {{"ab"}, {"ef", false}}), ""); // it paused for too long
  CHECK_EQ(compare({"ab", "ef"}, {{"ab"}, {"ef", false}}), "");
  CHECK_EQ(compare({"ab", "ab"}, {{"ab", false}, {"ab"}, {"ab"}}), "");
  CHECK_EQ(compare({"ab"}, {{"ab", false}, {"ab"}, {"ab"}}), missing);
  CHECK(!serial_port_check::is_part_of({"abcd"}, {"ab", "cd"}));
}
