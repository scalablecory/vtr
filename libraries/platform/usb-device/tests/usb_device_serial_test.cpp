// usb_device::serial, text to the computer: a row for each way in which a reader comes, leaves or
// is not there, what is kept meanwhile, and which characters may be missing or come twice.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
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
  for (const unsigned away_ms : {60u, 500u, 2000u}) {
    bench b;
    REQUIRE(b.plug_in());
    CHECK_EQ(b.read(150), "");
    b.text.add("old\n");
    b.host.idle(away_ms * ticks_per_ms);
    CHECK(!b.text.heard());
    b.text.add("new\n");
    CHECK_EQ(b.read(95), ""); // what lay in the controller was taken back
    CHECK_EQ(b.read(30), "old\r\nnew\r\n");
    CHECK_EQ(b.wrong(), "");
  }
}

TEST_CASE("usb-device serial: reads that are still queued when a port closes are no reader") {
  // Linux lets DTR fall first, and ends its reads after that.
  bench b;
  REQUIRE(b.plug_in());
  CHECK_EQ(b.open_and_read(150), "");
  CHECK(b.dtr(false) == ending::done);
  for (unsigned n = 0; n < 16; ++n) {
    const outcome one = b.host.in(2);
    CHECK((one.what == answer::nak || one.data.size == 0));
    b.host.idle(20 * ticks_per_us);
  }
  b.host.idle(300 * ticks_per_ms);
  CHECK(!b.text.heard());
  b.text.add("one\n");
  CHECK_EQ(b.open_and_read(95), "");
  CHECK_EQ(b.read(15), "one\r\n");
  CHECK_EQ(b.wrong(), "");
}

TEST_CASE("usb-device serial: a program without DTR is served after one that used it") {
  for (const unsigned queued : {0u, 1u, 5u, 16u}) {
    bench b;
    REQUIRE(b.plug_in());
    CHECK_EQ(b.open_and_read(150), "");
    CHECK(b.dtr(false) == ending::done);
    for (unsigned n = 0; n < queued; ++n) {
      (void)b.host.in(2);
      b.host.idle(50 * ticks_per_us);
    }
    b.host.idle(2000 * ticks_per_ms);
    b.text.add("one\n");
    CHECK(!b.text.heard());
    CHECK_EQ(b.read(95), "");
    CHECK_EQ(b.read(15), "one\r\n");
    CHECK_EQ(b.wrong(), "");
  }
}

TEST_CASE("usb-device serial: a computer that reads on after DTR fell takes no text") {
  bench b;
  REQUIRE(b.plug_in());
  CHECK_EQ(b.open_and_read(150), "");
  CHECK(b.dtr(false) == ending::done);
  b.text.add("one\n");
  unsigned empty_packets = 0;
  const std::uint64_t end = b.cable.now() + 3000 * ticks_per_ms;
  while (b.cable.now() < end) {
    const outcome one = b.host.in(2);
    CHECK_EQ(one.data.size, 0u);
    empty_packets += one.what == answer::data ? 1 : 0;
    b.host.idle(50 * ticks_per_us);
  }
  CHECK_EQ(empty_packets, 10u);
  CHECK(!b.text.heard());
  CHECK(!b.chip.watching()); // it has given up, and the program sleeps
  CHECK_EQ(b.open_and_read(150), "one\r\n");
  CHECK_EQ(b.wrong(), "");
}

TEST_CASE("usb-device serial: a lost ACK before text was taken back costs no text after it") {
  // The computer drops the next packet with that toggle as a repeat.
  enum class way : std::uint8_t { falls, again, waits };
  for (const way how : {way::falls, way::again, way::waits}) {
    bench b;
    REQUIRE(b.plug_in());
    CHECK_EQ(b.open_and_read(150), "");
    b.text.add("one\n");
    b.host.idle(100 * ticks_per_us);
    b.host.spoil_with = mishap::handshake_lost;
    b.host.spoil_at = b.host.transactions;
    CHECK_EQ(b.take_one(), "one\r\n");
    if (how == way::falls)
      CHECK(b.dtr(false) == ending::done);
    if (how == way::waits)
      b.host.idle(60 * ticks_per_ms);
    b.text.add("two\n");
    const std::string got = how == way::waits ? b.read(150) : b.open_and_read(150);
    CHECK_EQ(got, "one\r\ntwo\r\n"); // the first comes twice: the device cannot know
    CHECK(b.text.empty());
    CHECK_EQ(b.wrong(), "");
  }
}

TEST_CASE("usb-device serial: each request that sets DTR begins the pause, a repeated one too") {
  // `stty -hupcl` leaves DTR up when a port closes.
  bench b;
  REQUIRE(b.plug_in());
  CHECK_EQ(b.open_and_read(150), "");
  b.text.add("one\n");
  b.host.idle(ticks_per_ms); // it lies in the controller
  CHECK_EQ(b.open_and_read(95), "");
  CHECK_EQ(b.read(15), "one\r\n");
  CHECK_EQ(b.wrong(), "");
}

TEST_CASE("usb-device serial: a reader that stops for a while gets all that was said") {
  bench b;
  REQUIRE(b.plug_in());
  CHECK_EQ(b.open_and_read(150), "");
  CHECK(b.dtr(false) == ending::done); // an earlier program, whose end says nothing of this one
  CHECK_EQ(b.open_and_read(150), "");
  std::string all, got;
  for (unsigned n = 0; n < 20; ++n) {
    const std::string line = "row " + std::to_string(n);
    b.text.add(line + "\n");
    all += line + "\r\n";
    b.host.idle(n * 7 * ticks_per_ms); // from nothing to more than the time that it has
    got += b.read(3);
  }
  got += b.read(150);
  CHECK_EQ(got, all);
  CHECK_EQ(b.wrong(), "");
}

TEST_CASE("usb-device serial: a program that is away while a packet is taken and the bus reset") {
  // No ACK was lost: the controller knows that the computer has the packet.
  bench b;
  REQUIRE(b.plug_in());
  CHECK_EQ(b.open_and_read(150), "");
  b.text.add("once\n");
  b.device.poll();
  b.stuck = true;
  CHECK_EQ(b.host.in(2).data.size, 6u);
  b.host.reset();
  b.stuck = false;
  REQUIRE(b.host.meet());
  b.text.add("next\n");
  CHECK_EQ(b.open_and_read(150), "next\r\n");
  CHECK_EQ(b.wrong(), "");
}

TEST_CASE("usb-device serial: words that come first are told as gone when the computer has them") {
  bench b;
  std::string words = "[before:]\r\n" + std::string(100, 'x') + "\r\n";
  b.text.say_first(words);
  b.text.add(std::string(3000, 'y') + "\nlast\n"); // it drops what it kept, but never these
  REQUIRE(b.plug_in());
  CHECK(b.text.says_first());
  CHECK(!b.text.empty());
  std::string got = b.open_and_read(100);
  while (got.size() < words.size() && b.text.says_first())
    got += b.take_one();
  CHECK_EQ(got, words);
  b.host.idle(20 * ticks_per_us);
  CHECK(!b.text.says_first());
  words.assign(words.size(), '!'); // nobody looks there any more
  got = b.read(10);
  CHECK(got.starts_with("[") && got.find("characters are missing here]\r\n") != std::string::npos);
  CHECK(got.ends_with("\r\nlast\r\n"));
  CHECK(got.find('!') == std::string::npos);
  CHECK(b.text.empty());
  CHECK_EQ(b.wrong(), "");
}

TEST_CASE("usb-device serial: words that come first can be taken back at each moment") {
  std::string failed;
  for (unsigned at = 0; at < 300; ++at) {
    bench b;
    REQUIRE(b.plug_in());
    b.text.say_first("the words that came first, in more than one packet of 63 characters: ab\r\n");
    b.text.add("after\n");
    CHECK_EQ(b.open_and_read(99), "");
    const std::uint64_t end = b.cable.now() + 900 * ticks_per_us + at * ticks_per_us;
    std::string got;
    while (b.cable.now() < end)
      got += b.take_one();
    b.text.say_first({});
    got += b.read(5);
    if (b.text.says_first() || !got.ends_with("after\r\n") || !b.wrong().empty())
      failed += " " + std::to_string(at);
  }
  CHECK_EQ(failed, "");
}

TEST_CASE("usb-device serial: what the computer sends is taken for ever") {
  bench b;
  REQUIRE(b.plug_in());
  static constexpr std::array<std::byte, 64> typed{};
  for (unsigned n = 0; n < 10; ++n) {
    CHECK(b.host.out(2, std::span(typed).first(n % 3 == 0 ? 1 : 64)) == answer::ack);
    b.host.idle(20 * ticks_per_us);
  }
  CHECK_EQ(b.wrong(), "");
}

TEST_CASE("usb-device serial: SET_LINE_CODING is read back, and a refused one changes nothing") {
  bench b;
  REQUIRE(b.plug_in());
  const usb::setup_packet set{
      .request_type = 0x21, .request = 0x20, .value = 0, .index = 0, .length = 7};
  const usb::setup_packet get{
      .request_type = 0xa1, .request = 0x21, .value = 0, .index = 0, .length = 7};
  // PSTN 1.2, table 17: 9600 baud, 1 stop bit, no parity, 8 bits. By hand.
  const std::array<std::byte, 7> slow{std::byte{0x80}, std::byte{0x25}, {}, {}, {}, {},
                                      std::byte{8}};
  CHECK(b.host.control(set, slow).end == ending::done);
  CHECK(std::ranges::equal(b.host.control(get).data, slow));
  const std::array<std::byte, 6> broken{std::byte{1}, std::byte{2}, std::byte{3},
                                        std::byte{4}, std::byte{5}, std::byte{6}};
  CHECK(b.host.control(set, broken).end == ending::refused);
  CHECK(std::ranges::equal(b.host.control(get).data, slow));
  CHECK_EQ(b.wrong(), "");
}

TEST_CASE("usb-device serial: SET_INTERFACE in the middle of a text loses nothing") {
  // It sets the toggles of both sides to DATA0 (USB 2.0, 9.1.1.5), as the host does here.
  std::string failed;
  for (unsigned at = 0; at < 200; ++at) {
    bench b;
    REQUIRE(b.plug_in());
    CHECK_EQ(b.open_and_read(110), "");
    b.text.add("one\ntwo\n");
    std::string got;
    const std::uint64_t end = b.cable.now() + at * ticks_per_us;
    while (b.cable.now() < end)
      got += b.take_one();
    const bool done =
        b.host.control({.request_type = 0x01, .request = 11, .value = 0, .index = 1, .length = 0})
            .end == ending::done;
    b.text.add("three\n");
    got += b.read(5);
    if (!done || got != "one\r\ntwo\r\nthree\r\n" || !b.wrong().empty())
      failed += " " + std::to_string(at);
  }
  CHECK_EQ(failed, "");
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
