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

  explicit bench(bool settled = true) {
    wire.depth = 4096;
    port.start();
    if (settled) {
      clock.at += vtr::serial::settle;
      (void)port.poll();
    }
  }
  vtr::task<void> read(std::size_t room_size) {
    std::array<char, 128> room{};
    try {
      for (;;) {
        const std::string_view line = co_await port.read_line(std::span(room).first(room_size));
        got.emplace_back(line);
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
  lines sends(std::string_view text) {
    wire.sends(text);
    return take();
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
  CHECK(on.port.next_deadline() == on.clock.at + vtr::serial::settle);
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
  on.wire.sends("5 kg\n12.5 kg\n");
  on.clock.at += seconds(3); // the loop was busy
  CHECK(on.take() == lines{"12.5 kg"});
  CHECK(on.port.stats().cut == 1);
  on.port.stop();
}

TEST_CASE("serial port: a damaged character costs its line alone") {
  bench on;
  on.reads();
  on.wire.sends("one\ntw");
  on.wire.arrives({'o', flaw::damaged});
  CHECK(on.sends("\nthree\n") == lines{"one", "three"});
  CHECK(on.port.stats().damaged == 1);
  // The line end itself was damaged: two lines are glued, and both go.
  on.wire.sends("four");
  on.wire.arrives({'\n', flaw::damaged});
  CHECK(on.sends("five\nsix\n") == lines{"six"});
  CHECK(on.port.stats().damaged == 2);
  on.port.stop();
}

TEST_CASE("serial port: a BREAK drops the line it lies in, and what follows it to the line's end") {
  bench on;
  on.reads();
  on.wire.sends("one\ntw");
  on.wire.arrives({0, flaw::line_break});
  CHECK(on.sends("o\nthree\n") == lines{"one", "three"});
  CHECK(on.port.stats().damaged == 1);
  on.port.stop();
}

TEST_CASE("serial port: a loss whose place is known costs its line") {
  bench on;
  on.reads();
  on.wire.sends("one\ntw");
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
  on.wire.sends(many);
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
  on.wire.sends("one\ntwo\nthree\nfour\nfive\n");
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
  on.clock.at += vtr::serial::patience - milliseconds(1);
  CHECK(on.sends("5\n") == lines{"12.5"});
  CHECK(on.sends("12.").empty());
  on.clock.at += vtr::serial::patience;
  CHECK(on.sends("14.5\n15.5\n") == lines{"15.5"}); // it cannot know that "14.5" is whole
  CHECK(on.port.stats().unfinished == 1);
  on.port.stop();
}

TEST_CASE("serial port: stop ends the wait, keeps whole lines, and the next start begins anew") {
  bench on;
  on.wire.sends("one\ntwo\nhal");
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

  on.wire.sends("o\n");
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
    void listen(bool on) noexcept { wire.listen(on); }
    std::optional<vtr::serial::character> take() noexcept {
      const auto got = wire.take();
      return got && !got->placed ? wire.take() : got;
    }
  } it{wire};
  silent& uart() { return it; }
};

// One that tells a loss before it gives the characters that it lies behind.
struct hasty_rig : sim_rig {
  struct hasty {
    vtr::serial::testing::sim_receiver& wire;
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
           "characters that are lost are told, once");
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
    constexpr std::string_view what = "abcdefghijklmnop\n\n\n\n\n\r\r||||DBL!?";
    std::vector<std::uint8_t> input(1 + random() * 4u);
    const unsigned good = random() % 4u; // of 4 streams one has no flaw
    for (std::uint8_t& each : input)
      each = static_cast<std::uint8_t>(what[random() % (what.size() - (good == 0 ? 5 : 0))]);
    const serial_port_check::verdict got = serial_port_check::check(input);
    CHECK_EQ(got.wrong, "");
    given += got.given;
    dropped += got.dropped;
  }
  CHECK(given > 10'000);
  CHECK(dropped > 10'000);
}

TEST_CASE(
    "serial port: what comes after a loss was told is trusted again, also in the same batch") {
  std::string text = "|";
  for (int line = 0; line < 31; ++line)
    text += "abcdefg\n";
  text += "abcdef\n"; // 255 characters, and the loss is the last that one look takes
  text += "!|ff\ngg\n|";
  const auto* bytes = reinterpret_cast<const std::uint8_t*>(text.data());
  const serial_port_check::verdict got = serial_port_check::check({bytes, text.size()});
  CHECK_EQ(got.wrong, "");
  CHECK_EQ(got.given, 1u); // "gg": "ff" may be the rest of what was lost
}

TEST_CASE("serial port: the model finds a glued line") {
  // What a port gives that takes no notice of a loss.
  CHECK_EQ(serial_port_check::compare({"ab", "abcd"}, {"ab", "ef"}), "a line that nobody sent");
  CHECK_EQ(serial_port_check::compare({"ab"}, {"ab", "ef"}), "a good line is missing");
  CHECK_EQ(serial_port_check::compare({"ab", "ef"}, {"ab"}), "a line that nobody sent");
}
