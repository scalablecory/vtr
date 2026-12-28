// usb_device::device: the requests of USB 2.0's chapter 9, those that it answers and those that it
// refuses, at each stage, and a control transfer that the host spoils, breaks off or begins anew.
// The descriptors are held against the host side's parsers.
#include <array>
#include <cstdint>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/usb.hpp>
#include <vtr/usb_device/device.hpp>

#include "usb_device_bench.hpp"

using namespace usb_device_tests;
using vtr::usb_device::stage;

namespace {

using numbers = std::vector<unsigned>;

numbers list(auto... values) { return {static_cast<unsigned>(values)...}; }
numbers list_of(const std::vector<std::byte>& bytes) {
  numbers out;
  for (const std::byte b : bytes)
    out.push_back(std::to_integer<unsigned>(b));
  return out;
}

usb::setup_packet ask(unsigned type, unsigned request, unsigned value, unsigned index,
                      unsigned length) {
  return {.request_type = static_cast<std::uint8_t>(type),
          .request = static_cast<std::uint8_t>(request),
          .value = static_cast<std::uint16_t>(value),
          .index = static_cast<std::uint16_t>(index),
          .length = static_cast<std::uint16_t>(length)};
}
// GET_CONFIGURATION: the shortest question with an answer.
numbers configuration_of(bench& b) { return list_of(b.host.control(ask(0x80, 8, 0, 0, 1)).data); }

TEST_CASE("usb-device: a host meets it, and its descriptors parse") {
  bench b;
  CHECK(b.device.at() == stage::away);
  REQUIRE(b.plug_in());
  CHECK(b.device.at() == stage::configured);
  CHECK_EQ(b.chip.address(), 5);
  const auto parsed = usb::parse_configuration_header(b.host.parts);
  REQUIRE(parsed.has_value());
  CHECK_EQ(parsed->total_length, 67);
  usb::descriptor_walker walk(b.host.parts);
  unsigned interfaces = 0, endpoints = 0;
  while (const auto view = walk.next()) {
    interfaces += usb::parse_interface(*view).has_value() ? 1 : 0;
    endpoints += usb::parse_endpoint(*view).has_value() ? 1 : 0;
  }
  CHECK(!walk.malformed());
  CHECK_EQ(interfaces, 2u);
  CHECK_EQ(endpoints, 3u);
  CHECK_EQ(b.wrong(), "");
}

TEST_CASE("usb-device: each byte of a serial port's descriptors") {
  bench b;
  REQUIRE(b.plug_in());
  // Table 9-8, by hand: USB 2.0, class 2/2/0, 64 bytes, 1209:0001, 1.00, two texts, one
  // configuration.
  CHECK(list_of(b.host.about) ==
        list(18, 1, 0, 2, 2, 2, 0, 64, 0x09, 0x12, 1, 0, 0, 1, 1, 2, 0, 1));
  CHECK(list_of(b.host.parts) ==
        list(9, 2, 67, 0, 2, 1, 0, 0x80, 50, // 9.6.3: 2 interfaces, the cable's power, 100 mA
             9, 4, 0, 0, 1, 2, 2, 0, 0,      // 9.6.5: communications, abstract control model
             5, 0x24, 0, 0x20, 0x01,         // CDC 1.2, 5.2.3.1: release 1.20
             5, 0x24, 1, 0, 1,               // PSTN 1.2, 5.3.1: no call management
             4, 0x24, 2, 2,                  // 5.3.2: the line's coding and state
             5, 0x24, 6, 0, 1,               // CDC 1.2, 5.2.3.2: interfaces 0 and 1 are one
             7, 5, 0x81, 3, 16, 0, 255,      // 9.6.6: interrupt
             9, 4, 1, 0, 2, 0x0a, 0, 0, 0,   // data
             7, 5, 0x82, 2, 64, 0, 0,        // bulk, to the host
             7, 5, 0x02, 2, 64, 0, 0));      // and from it
}

TEST_CASE("usb-device: its texts are string descriptors, and one that it lacks is refused") {
  bench b;
  REQUIRE(b.plug_in());
  const auto text = [&](unsigned index, unsigned length) {
    return b.host.control(ask(0x80, 6, 0x0300 | index, index == 0 ? 0 : 0x0409, length));
  };
  CHECK(list_of(text(0, 255).data) == list(4, 3, 0x09, 0x04));
  CHECK(list_of(text(1, 255).data) == list(8, 3, 'v', 0, 't', 0, 'r', 0));
  CHECK(list_of(text(1, 2).data) == list(8, 3)); // how a host asks for the size
  CHECK(text(3, 255).end == ending::refused);    // no serial number
  CHECK(text(9, 255).end == ending::refused);
  CHECK_EQ(b.wrong(), "");
}

TEST_CASE("usb-device: requests that it cannot do are refused, and the next one is answered") {
  const auto refused = [](unsigned type, unsigned request, unsigned value, unsigned index,
                          unsigned length) {
    bench b;
    REQUIRE(b.plug_in());
    const bool is =
        b.host.control(ask(type, request, value, index, length)).end == ending::refused &&
        b.device.at() == stage::configured && configuration_of(b) == list(1);
    const std::string which = std::to_string(type) + " " + std::to_string(request) + " " +
                              std::to_string(value) + " " + std::to_string(index);
    CHECK_EQ(is ? "" : which, "");
    CHECK_EQ(b.wrong(), "");
  };
  refused(0x80, 6, 0x0600, 0, 10); // DEVICE_QUALIFIER: no high speed
  refused(0x80, 6, 0x0201, 0, 9);  // a second configuration
  refused(0x80, 6, 0x0101, 0, 18); // a second device descriptor
  refused(0x00, 5, 7, 0, 0);       // SET_ADDRESS while configured
  refused(0x00, 9, 2, 0, 0);       // SET_CONFIGURATION to one that is not there
  refused(0x00, 9, 0x0101, 0, 0);
  refused(0x01, 11, 1, 0, 0);   // SET_INTERFACE: no alternate setting
  refused(0x01, 11, 0, 2, 0);   // nor a third interface
  refused(0x81, 10, 0, 2, 1);   // GET_INTERFACE of it
  refused(0x00, 3, 1, 0, 0);    // SET_FEATURE: no remote wake-up
  refused(0x02, 3, 0, 0x83, 0); // to halt an endpoint that it lacks
  refused(0x82, 0, 0, 0x83, 2); // GET_STATUS of it
  refused(0x80, 0, 0, 0, 3);    // GET_STATUS of a wrong length
  refused(0x80, 12, 0, 0, 2);   // SYNCH_FRAME
  refused(0x80, 200, 0, 0, 2);  // no such request
  refused(0xc0, 1, 0, 0, 2);    // a vendor's
  refused(0xa1, 0x7f, 0, 0, 2); // of the class, and not known
  refused(0xa1, 0x21, 0, 1, 7); // GET_LINE_CODING of the wrong interface
}

TEST_CASE("usb-device: it answers GET_STATUS, GET_INTERFACE and a halt that it was told of") {
  bench b;
  REQUIRE(b.plug_in());
  const auto state = [&](unsigned type, unsigned index) {
    return list_of(b.host.control(ask(type, 0, 0, index, 2)).data);
  };
  CHECK(state(0x80, 0) == list(0, 0));
  CHECK(state(0x81, 1) == list(0, 0));
  CHECK(state(0x82, 0x80) == list(0, 0));
  CHECK(list_of(b.host.control(ask(0x81, 10, 0, 1, 1)).data) == list(0));
  CHECK(b.host.control(ask(0x01, 11, 0, 1, 0)).end == ending::done);
  CHECK(b.host.control(ask(0x02, 3, 0, 0x82, 0)).end == ending::done);
  CHECK(state(0x82, 0x82) == list(1, 0));
  CHECK(state(0x82, 0x02) == list(0, 0)); // the other direction is another endpoint
  CHECK(b.host.in(2).what == answer::stall);
  CHECK(b.host.control(usb::clear_halt(0x82)).end == ending::done);
  b.host.forget_toggle(0x82);
  CHECK(state(0x82, 0x82) == list(0, 0));
  CHECK(b.host.in(2).what == answer::data); // what lay there goes on
  CHECK_EQ(b.wrong(), "");
}

TEST_CASE("usb-device: a configuration chosen again, or an interface set, begins anew") {
  // Halts end and toggles go back to DATA0 (9.1.1.5). The host here expects DATA0 after both.
  for (const bool whole : {true, false}) {
    bench b;
    REQUIRE(b.plug_in());
    CHECK(b.host.in(1).what == answer::nak); // the interrupt endpoint is there, and has nothing
    CHECK(b.host.in(2).what == answer::data);
    CHECK(b.host.out(2, {}) == answer::ack);
    b.host.idle(20 * ticks_per_us);
    CHECK(b.host.control(ask(0x02, 3, 0, 0x82, 0)).end == ending::done);
    CHECK(b.host.in(2).what == answer::stall);
    CHECK(whole ? b.host.choose(1) : b.host.control(ask(0x01, 11, 0, 1, 0)).end == ending::done);
    CHECK(list_of(b.host.control(ask(0x82, 0, 0, 0x82, 2)).data) == list(0, 0));
    CHECK_EQ(b.open_and_read(110), "");
    b.text.add("x");
    CHECK_EQ(b.read(5), "x");
    CHECK(b.host.out(2, {}) == answer::ack);
    b.host.idle(20 * ticks_per_us);
    CHECK_EQ(b.received(), 2u);
    CHECK_EQ(b.wrong(), "");
  }
}

TEST_CASE("usb-device: SET_INTERFACE leaves the endpoints of the other interface as they are") {
  bench b;
  REQUIRE(b.plug_in());
  CHECK(b.host.control(ask(0x02, 3, 0, 0x82, 0)).end == ending::done);
  CHECK(b.host.control(ask(0x01, 11, 0, 0, 0)).end == ending::done);
  CHECK(b.host.in(2).what == answer::stall);
  CHECK(list_of(b.host.control(ask(0x82, 0, 0, 0x82, 2)).data) == list(1, 0));
  CHECK_EQ(b.wrong(), "");
}

TEST_CASE("usb-device: before it has an address, and before a configuration") {
  bench b;
  b.device.connect();
  b.host.reset();
  CHECK(b.device.at() == stage::met);
  CHECK(b.host.control(usb::set_configuration(1)).end == ending::refused);
  CHECK(b.host.control(usb::set_address(9)).end == ending::done);
  b.host.address = 9;
  CHECK(b.device.at() == stage::addressed);
  CHECK(configuration_of(b) == list(0));
  CHECK(b.host.control(ask(0x82, 0, 0, 0x82, 2)).end == ending::refused);
  CHECK(b.host.control(ask(0xa1, 0x21, 0, 0, 7)).end == ending::refused); // the class's
  CHECK(b.host.choose(1));
  CHECK(b.chip.is_open(0x82));
  CHECK(b.host.choose(0));
  CHECK(!b.chip.is_open(0x82));
  CHECK(b.device.at() == stage::addressed);
  CHECK_EQ(b.wrong(), "");
}

TEST_CASE("usb-device: data that end with a full packet are followed by an empty one") {
  bench b;
  REQUIRE(b.plug_in());
  // The name is 31 characters: 64 bytes, one full packet. Without the empty one the host waits.
  const auto name = [&](unsigned length) {
    return b.host.control(ask(0x80, 6, 0x0302, 0x0409, length));
  };
  CHECK(name(255).end == ending::done);
  CHECK_EQ(name(255).data.size(), 64u);
  CHECK(name(64).end == ending::done); // the host has all that it asked for
  CHECK_EQ(name(64).data.size(), 64u);
  CHECK_EQ(name(63).data.size(), 63u);
  // The configuration is 64 and 3 bytes.
  CHECK_EQ(b.host.control(ask(0x80, 6, 0x0200, 0, 64)).data.size(), 64u);
  CHECK_EQ(b.host.control(ask(0x80, 6, 0x0200, 0, 65)).data.size(), 65u);
  CHECK_EQ(b.host.control(ask(0x80, 6, 0x0200, 0, 255)).data.size(), 67u);
  CHECK_EQ(b.wrong(), "");
}

TEST_CASE("usb-device: every packet of a meeting is lost once in each way, and it still succeeds") {
  std::uint64_t all = 0;
  {
    bench b;
    REQUIRE(b.plug_in());
    all = b.host.transactions;
  }
  // Four times data (3, 3, 3 and, for 67 bytes, 4) and twice none (2 each).
  REQUIRE(all == 17);
  std::string failed;
  for (const mishap how : {mishap::token_lost, mishap::data_damaged, mishap::handshake_lost})
    for (std::uint64_t nth = 0; nth < all; ++nth) {
      bench b;
      b.host.spoil_at = nth;
      b.host.spoil_with = how;
      // A lost ACK of SET_ADDRESS' last packet leaves the two with different addresses. A computer
      // resets the bus then, and so does this one.
      const bool met = b.plug_in() || b.host.meet();
      if (!met || b.device.at() != stage::configured || !b.wrong().empty())
        failed += " " + std::to_string(static_cast<int>(how)) + ":" + std::to_string(nth);
    }
  CHECK_EQ(failed, "");
}

TEST_CASE("usb-device: a host that breaks a request off at any packet gets the next one answered") {
  // 0: after the setup packet; 1: and one IN; 2: and both; 3: and the empty packet too early.
  std::string failed;
  for (unsigned cut = 0; cut < 4; ++cut) {
    bench b;
    REQUIRE(b.plug_in());
    REQUIRE(b.host.setup(usb::get_descriptor(usb::descriptor::configuration, 0, 255)));
    b.host.idle(20 * ticks_per_us);
    if (cut == 1 || cut == 2)
      for (unsigned n = 0; n < cut; ++n) {
        CHECK(b.host.in(0).what == answer::data);
        b.host.idle(20 * ticks_per_us);
      }
    if (cut == 3) {
      CHECK(b.host.out(0, {}) == answer::ack);
      b.host.idle(20 * ticks_per_us);
      CHECK(b.host.in(0).what == answer::nak); // nothing is left for the wrong request
    }
    if (configuration_of(b) != list(1) || !b.wrong().empty())
      failed += " " + std::to_string(cut);
  }
  CHECK_EQ(failed, "");
}

TEST_CASE("usb-device: a doubtful request is refused, and answered when it is asked again") {
  bench b;
  REQUIRE(b.plug_in());
  b.chip.next_is_doubtful = true;
  CHECK(b.host.control(ask(0x80, 8, 0, 0, 1)).end == ending::refused);
  CHECK(configuration_of(b) == list(1));
}

TEST_CASE("usb-device: a doubtful request without data is obeyed") {
  // The host took an old empty packet for this one's end: no refusal would reach it.
  bench b;
  REQUIRE(b.plug_in());
  b.chip.next_is_doubtful = true;
  CHECK(b.host.control(usb::set_configuration(0)).end == ending::done);
  CHECK(configuration_of(b) == list(0));
}

TEST_CASE("usb-device: the host's data are taken whole or not at all") {
  bench b;
  REQUIRE(b.plug_in());
  const std::array<std::byte, 8> line{
      std::byte{0x80}, std::byte{0x25}, {}, {}, {}, {}, std::byte{8}, {}};
  const auto set = [&](unsigned says, std::size_t sends) {
    return b.host.control(ask(0x21, 0x20, 0, 0, says), std::span(line).first(sends)).end;
  };
  CHECK(set(7, 7) == ending::done);
  CHECK(list_of(b.host.control(ask(0xa1, 0x21, 0, 0, 7)).data) == list(0x80, 0x25, 0, 0, 0, 0, 8));
  CHECK(set(7, 6) == ending::refused);
  CHECK(set(7, 8) == ending::refused);
  CHECK(set(8, 8) == ending::refused);
  CHECK_EQ(b.wrong(), "");
}

TEST_CASE("usb-device: a reset at any moment of a meeting is followed by a whole one") {
  std::string failed;
  for (unsigned at = 0; at < 60; ++at) {
    bench b;
    REQUIRE(b.plug_in());
    REQUIRE(b.host.setup(usb::get_descriptor(usb::descriptor::configuration, 0, 255)));
    b.host.idle(at * ticks_per_us);
    if (!b.host.meet() || b.device.at() != stage::configured || !b.wrong().empty())
      failed += " " + std::to_string(at);
  }
  CHECK_EQ(failed, "");
}

TEST_CASE("usb-device: a program that is stuck for less than the host's patience is still met") {
  bench b;
  REQUIRE(b.plug_in());
  b.stuck = true;
  REQUIRE(b.host.setup(usb::get_descriptor(usb::descriptor::device, 0, 18)));
  for (unsigned n = 0; n < 40; ++n) {
    CHECK(b.host.in(0).what == answer::nak);
    b.host.idle(ticks_per_ms);
  }
  b.stuck = false;
  b.host.idle(20 * ticks_per_us);
  CHECK_EQ(b.host.in(0).data.size, 18u);
}

} // namespace
