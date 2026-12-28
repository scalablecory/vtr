// usb_device::serial, text to the computer: a row for each way in which a reader comes, leaves or
// is not there, what is kept meanwhile, and which characters may be missing or come twice.
#include <cstdint>
#include <string>
#include <string_view>
#include <vtr/testing/testing.hpp>
#include <vtr/usb_device/serial.hpp>

#include "usb_device_bench.hpp"

using namespace usb_device_tests;

namespace {

TEST_CASE("usb-device serial: what was said before a reader came is read first") {
  bench b;
  b.text.add("started\n");
  CHECK(!b.text.heard());
  REQUIRE(b.plug_in());
  b.host.idle(500 * ticks_per_ms);
  CHECK(!b.text.empty());
  CHECK_EQ(b.open_and_read(150), "started\r\n");
  CHECK(b.text.heard());
  CHECK(b.text.empty());
  b.text.add("and on\n");
  CHECK_EQ(b.read(5), "and on\r\n");
  CHECK_EQ(b.wrong(), "");
}

TEST_CASE("usb-device serial: nothing goes to a reader in the first 100 ms") {
  bench b;
  b.text.add("x\n");
  REQUIRE(b.plug_in());
  CHECK_EQ(b.open_and_read(95), "");
  CHECK_EQ(b.read(15), "x\r\n");
  CHECK(!b.chip.watching()); // the millisecond's interrupt ends with the pause
}

TEST_CASE("usb-device serial: a reader that never sets DTR is served too") {
  bench b;
  b.text.add("hello\n");
  REQUIRE(b.plug_in());
  CHECK_EQ(b.read(150), "hello\r\n");
  CHECK_EQ(b.wrong(), "");
}

TEST_CASE("usb-device serial: the oldest lines go, and the reader is told how much") {
  bench b;
  REQUIRE(b.plug_in());
  b.host.idle(ticks_per_ms);
  for (unsigned n = 100; n < 200; ++n)
    b.text.add("line " + std::to_string(n) + "\n"); // 10 characters each on the cable
  const std::string got = b.open_and_read(200);
  CHECK_EQ(got.substr(0, got.find("line")), "[750 characters are missing here]\r\n");
  CHECK_EQ(got.substr(got.find("line"), 10), "line 175\r\n");
  CHECK(got.ends_with("line 199\r\n"));
  CHECK_EQ(b.wrong(), "");
}

TEST_CASE("usb-device serial: a packet that lies there while much is said is counted once") {
  bench b;
  REQUIRE(b.plug_in());
  CHECK_EQ(b.open_and_read(150), "");
  b.text.add("first\n");
  b.device.poll(); // it lies in the controller, and nobody takes it
  const std::string line(48, '.');
  unsigned said = 0;
  for (; said < 2000; ++said) // 100,000 characters: positions in the ring wrap
    b.text.add(line + "\n");
  const std::string got = b.read(300);
  CHECK(got.starts_with("first\r\n["));
  const std::string note = got.substr(7, got.find(']') - 7);
  const auto kept = got.size() - got.find(line);
  CHECK_EQ(note, "[" + std::to_string(2000 * 50 - kept) + " characters are missing here");
  CHECK_EQ(b.wrong(), "");
}

TEST_CASE("usb-device serial: a note begins a line when the text before it was cut in one") {
  bench b;
  REQUIRE(b.plug_in());
  CHECK_EQ(b.open_and_read(150), "");
  b.text.add(std::string(70, 'a') + "\n");
  b.device.poll(); // 63 of them are on their way
  for (unsigned n = 0; n < 10; ++n)
    b.text.add(std::string(48, 'b') + "\n");
  const std::string got = b.read(100);
  // The rest of the first line is 9 characters; the ring holds 5 of the other lines, of 50 each.
  CHECK_EQ(got.substr(0, got.find('b')),
           std::string(63, 'a') + "\r\n[259 characters are missing here]\r\n");
  CHECK_EQ(b.wrong(), "");
}

TEST_CASE("usb-device serial: a note begins a line also when the packet after the cut came back") {
  bench b;
  REQUIRE(b.plug_in());
  CHECK_EQ(b.open_and_read(150), "");
  b.text.add(std::string(70, 'a') + "\n");
  REQUIRE(b.host.in(2).data.size == 63); // the cut
  b.host.idle(20 * ticks_per_us);        // the line's end lies ready
  CHECK(b.dtr(false) == ending::done);   // and comes back
  for (unsigned n = 0; n < 10; ++n)
    b.text.add(std::string(48, 'b') + "\n");
  const std::string got = b.open_and_read(150);
  CHECK_EQ(got.substr(0, got.find('b')), "\r\n[259 characters are missing here]\r\n");
  CHECK_EQ(b.wrong(), "");
}

TEST_CASE("usb-device serial: a reader that leaves with a packet untaken loses nothing") {
  bench b;
  REQUIRE(b.plug_in());
  CHECK_EQ(b.open_and_read(150), "");
  b.text.add("one\n");
  b.host.idle(ticks_per_ms);
  CHECK(b.dtr(false) == ending::done);
  b.text.add("two\n");
  b.host.idle(5 * ticks_per_ms);
  CHECK(!b.text.heard());
  CHECK_EQ(b.open_and_read(150), "one\r\ntwo\r\n");
  CHECK_EQ(b.wrong(), "");
}

TEST_CASE("usb-device serial: heard() ends when a reader stops taking") {
  bench b;
  REQUIRE(b.plug_in());
  CHECK_EQ(b.open_and_read(150), "");
  CHECK(b.text.heard());
  b.text.add("x");
  b.host.idle(40 * ticks_per_ms);
  CHECK(b.text.heard());
  b.host.idle(20 * ticks_per_ms);
  CHECK(!b.text.heard());
}

TEST_CASE("usb-device serial: a second reader without DTR gets its pause again") {
  bench b;
  REQUIRE(b.plug_in());
  CHECK_EQ(b.read(150), "");
  b.text.add("old\n");
  b.host.idle(2000 * ticks_per_ms);
  b.text.add("new\n");
  CHECK_EQ(b.read(90), "old\r\n"); // it lay in the controller
  CHECK_EQ(b.read(30), "new\r\n");
}

TEST_CASE("usb-device serial: a cable that is pulled and put back loses nothing that was kept") {
  bench b;
  REQUIRE(b.plug_in());
  CHECK_EQ(b.open_and_read(150), "");
  b.cable.plug(false);
  b.text.add("in the dark\n");
  b.host.idle(10 * ticks_per_ms);
  CHECK(b.device.asleep());
  CHECK(!b.text.heard());
  b.cable.plug(true);
  REQUIRE(b.host.meet());
  CHECK(!b.device.asleep());
  CHECK_EQ(b.open_and_read(150), "in the dark\r\n");
  CHECK_EQ(b.wrong(), "");
}

TEST_CASE("usb-device serial: a computer that sleeps and wakes reads on") {
  bench b;
  REQUIRE(b.plug_in());
  CHECK_EQ(b.open_and_read(150), "");
  b.cable.frames(false);
  b.host.idle(5 * ticks_per_ms);
  CHECK(b.device.asleep());
  b.text.add("good morning\n");
  b.cable.frames(true);
  b.host.idle(2 * ticks_per_ms);
  CHECK(!b.device.asleep());
  CHECK_EQ(b.read(5), "good morning\r\n");
}

// The text is cut by a bus reset at each microsecond over two packets. What the reader has got in
// all is the text, but for the last packet before the reset, which may come twice.
TEST_CASE("usb-device serial: a reset in the middle of a text loses nothing") {
  std::string said, wire_form;
  for (unsigned n = 10; n < 30; ++n) {
    said += "row " + std::to_string(n) + "\n";
    wire_form += "row " + std::to_string(n) + "\r\n";
  }
  std::string failed;
  unsigned twice = 0;
  for (unsigned at = 0; at < 200; ++at) {
    bench b;
    REQUIRE(b.plug_in());
    REQUIRE(b.open_and_read(120).empty());
    b.text.add(said);
    std::string before;
    const std::uint64_t end = b.cable.now() + at * ticks_per_us;
    while (b.cable.now() < end) {
      const outcome one = b.host.in(2);
      for (const std::byte c : one.data.view())
        before.push_back(static_cast<char>(c));
    }
    REQUIRE(b.host.meet());
    const std::string after = b.open_and_read(130);
    const std::size_t all = before.size() + after.size();
    twice += all > wire_form.size() ? 1 : 0;
    if (!wire_form.ends_with(after) || !wire_form.starts_with(before) || all < wire_form.size() ||
        all > wire_form.size() + 63 || !b.wrong().empty())
      failed += " " + std::to_string(at);
  }
  CHECK_EQ(failed, "");
  CHECK_EQ(twice, 0u); // the host here finishes each packet before it resets the bus
}

} // namespace
