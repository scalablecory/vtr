// The board's messages in words: a record asked for as what it is, times and errors with
// their units, and the serial line read back (text_reader.hpp).
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

#include <vtr/hatproto/frame.hpp>
#include <vtr/hatproto/payloads.hpp>
#include <vtr/hatproto/text.hpp>
#include <vtr/hatproto/text_reader.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/timebase/text.hpp>

using namespace vtr;
using hatproto::command, hatproto::error, hatproto::mode, hatproto::pvtrs, hatproto::pvtrt,
    hatproto::pvtrx, hatproto::text_reader;

namespace {
// "BODY" as a line, with its checksum (nmea's function, held by nmea's own tests).
std::string line(std::string_view body) {
  const unsigned sum = nmea::checksum(body);
  constexpr std::string_view hex = "0123456789ABCDEF";
  return "$" + std::string(body) + "*" + hex[sum >> 4] + hex[sum & 15] + "\r\n";
}

// Feeds all of it, and says how many lines of the board's it had.
int feed(text_reader& hat, std::string_view text) {
  int lines = 0;
  for (const char c : text)
    lines += hat.feed(c) ? 1 : 0;
  return lines;
}

// Whether a line with this body is taken, and as a T.
template <class T>
bool taken(std::string_view body) {
  text_reader hat;
  bool now = false;
  for (const char c : line(body))
    now = hat.feed(c) || now;
  if (!now)
    CHECK_EQ(hat.counters().refused, 1u); // whole, and the board's
  return now && hat.counters().read == 1;
}

template <class T>
std::string said(const T& value) {
  std::array<char, 128> out{};
  const auto size = hatproto::format_sentence(out, value);
  REQUIRE(size.has_value());
  return {out.data(), *size};
}
} // namespace

TEST_CASE("a record is what one asks for, or the error says why not") {
  std::array<std::byte, 256> wire{};
  hatproto::epoch sent{.tai_seconds = 1'797'000'037, .mode = mode::lock};
  const auto size = hatproto::encode_frame(wire, 7, sent);
  REQUIRE(size.has_value());
  hatproto::frame_decoder decoder;
  std::span<const std::byte> bytes(wire.data(), *size);
  auto frame = decoder.next(bytes);
  REQUIRE(frame.has_value());
  const auto second = frame->as<hatproto::epoch>();
  REQUIRE(second.has_value());
  CHECK_EQ(second->tai_seconds, 1'797'000'037);
  CHECK(second->mode == mode::lock);
  const auto other = frame->as<hatproto::cross>();
  REQUIRE(!other);
  CHECK(other.error() == error::another_kind);
  CHECK(describe(other.error()) == std::string_view("this is a message of another kind"));
  frame->payload = frame->payload.first(20);
  const auto cut = frame->as<hatproto::epoch>();
  REQUIRE(!cut);
  CHECK(cut.error() == error::truncated);
}

TEST_CASE("an epoch says its time, its pulses and how good it is, in units") {
  hatproto::epoch second{.tai_seconds = 1'797'000'037};
  second.time_sigma = 6 * hatproto::scaled_ns_per_ns;
  second.gnss_offset = 5 * hatproto::scaled_ns_per_ns / 2;
  second.ocxo_offset = -3 * hatproto::scaled_ns_per_ns;
  second.ensemble_offset = 1 * hatproto::scaled_ns_per_ns;
  CHECK(!second.gnss_pulse());
  CHECK(!second.ocxo_pulse());
  CHECK(!second.ensemble_pulse());
  second.edges = hatproto::edge::gnss;
  REQUIRE(second.gnss_pulse().has_value());
  CHECK(!second.ocxo_pulse());
  CHECK_EQ(second.gnss_pulse()->behind().ns(), timebase::ns(2.5).ns()); // late: it is behind
  second.edges = hatproto::edge::all;
  CHECK_EQ(second.ocxo_pulse()->ahead().ns(), timebase::ns(3).ns());
  CHECK_EQ(second.ensemble_pulse()->behind().ns(), timebase::ns(1).ns());
  CHECK_EQ(second.good_to().ns(), timebase::ns(12).ns()); // twice the deviation on the wire
  CHECK(timebase::format_tai(second.time()).view() == "2026-12-11 14:40:37");
}

TEST_CASE("the serial line is read back as it was meant, among the receiver's sentences") {
  pvtrt second;
  second.time = {2026, 12, 31, 23, 59, 60};
  second.mode = mode::holdover;
  second.ocxo_offset = -(1234 * hatproto::scaled_ns_per_ns + 32768);
  second.ensemble_offset = 1; // too small for the text
  second.sigma = 7 * 65536;
  pvtrs state;
  state.mode = mode::recovery;
  state.fix = 3;
  state.satellites = 9;
  state.receiver_resets = 65535;
  state.ocxo_temperature_mc = -5250;
  state.coarse = 0xffffffffu;
  state.fine = 7;
  state.alarms = 0x80000012u;
  const pvtrx clock{.time = {.hour = 23, .minute = 59, .second = 60},
                    .count = {.cycles = 123'456'789'012, .fraction = 0x80000000u}};

  text_reader hat;
  CHECK_EQ(feed(hat, ",0.9,58.0*11\r\n$GPGGA,1,2*50\r\n"), 0);
  CHECK_EQ(feed(hat, line("GPGGA,,,,,,0,,,,,,,,") + said(second)), 1);
  const auto* one = hat.as<pvtrt>();
  REQUIRE(one != nullptr);
  CHECK(hat.as<pvtrs>() == nullptr);
  CHECK(timebase::format(one->utc()).view() == "2026-12-31 23:59:60");
  CHECK(one->mode == mode::holdover);
  CHECK(!one->gnss_pulse());
  REQUIRE(one->ocxo_pulse().has_value());
  CHECK_EQ(one->ocxo_pulse()->ahead().ns(), timebase::ns(1234.5).ns());
  CHECK_EQ(one->ensemble_pulse()->size().ns(), 0.0);
  CHECK_EQ(one->good_to()->ns(), timebase::ns(14).ns());

  CHECK_EQ(feed(hat, said(state)), 1);
  const auto* two = hat.as<pvtrs>();
  REQUIRE(two != nullptr);
  CHECK(two->mode == mode::recovery);
  CHECK_EQ(int(two->fix), 3);
  CHECK_EQ(int(two->satellites), 9);
  CHECK_EQ(two->receiver_resets, state.receiver_resets);
  CHECK(!two->holdover_1h);
  CHECK_EQ(two->ocxo_temperature_mc.value_or(0), -5250);
  CHECK_EQ(two->coarse, state.coarse);
  CHECK_EQ(two->fine, state.fine);
  CHECK_EQ(two->alarms, state.alarms);

  CHECK_EQ(feed(hat, said(clock)), 1);
  const auto* three = hat.as<pvtrx>();
  REQUIRE(three != nullptr);
  CHECK_EQ(int(three->time.second), 60);
  CHECK_EQ(three->count.cycles, clock.count.cycles);
  CHECK_EQ(three->count.fraction, clock.count.fraction);
  CHECK_EQ(three->count.millionths(), 500'000u);

  CHECK_EQ(feed(hat, "$PVTRC,BAUD,OK*55\r\n"), 1);
  const auto* four = hat.as<command>();
  REQUIRE(four != nullptr);
  CHECK(four->name == "BAUD");
  CHECK_EQ(int(four->arg_count), 1);
  CHECK(four->args[0] == "OK");

  CHECK(!hat.feed('$'));
  CHECK(hat.as<command>() == nullptr);
  CHECK_EQ(hat.counters().read, 4u);
  CHECK_EQ(hat.counters().other, 1u);
  CHECK_EQ(hat.counters().refused, 0u);
  CHECK_EQ(hat.counters().damaged, 1u); // the $GPGGA with a wrong checksum
}

TEST_CASE("every thousandth and every millionth survives the way there and back") {
  for (const std::int64_t milli : {1L, 2L, 3L, 499L, 500L, 999L, 9'999'999'999L, 1'234'567'891L}) {
    std::string number = std::to_string(milli % 1000);
    number = std::to_string(milli / 1000) + "." + std::string(3 - number.size(), '0') + number;
    const std::string body = "PVTRT,000000,01,01,2026,L,-" + number + "," + number + ",," + number;
    CHECK(taken<pvtrt>(body)); // and so its own line is this one again
  }
  for (std::uint32_t micro = 0; micro < 1'000'000; micro += 997) {
    std::string part = std::to_string(micro);
    part = std::string(6 - part.size(), '0') + part;
    text_reader hat;
    CHECK_EQ(feed(hat, line("PVTRX,000000,1,0." + part)), 1);
    CHECK_EQ(hat.as<pvtrx>() ? hat.as<pvtrx>()->count.millionths() : 0u, micro);
  }
  CHECK_EQ((hatproto::pi_count{.cycles = 1, .fraction = 0xffffffffu}).millionths(), 999'999u);
  // To the nearest step of the wire: 0.003 ns are 196.6 of them.
  text_reader hat;
  CHECK_EQ(feed(hat, line("PVTRT,000000,01,01,2026,L,0.003,-0.003,,")), 1);
  REQUIRE(hat.as<pvtrt>() != nullptr);
  CHECK_EQ(hat.as<pvtrt>()->gnss_offset.value_or(0), 197);
  CHECK_EQ(hat.as<pvtrt>()->ocxo_offset.value_or(0), -197);
}

TEST_CASE("a line whose values cannot be, or are written otherwise, is refused and counted") {
  CHECK(taken<pvtrt>("PVTRT,235959,28,02,2027,L,1.000,,,1.000"));
  CHECK(!taken<pvtrt>("PVTRT,235959,29,02,2027,L,1.000,,,1.000")); // no such day
  CHECK(taken<pvtrt>("PVTRT,235959,29,02,2028,L,1.000,,,1.000"));
  CHECK(!taken<pvtrt>("PVTRT,235959,01,13,2027,L,1.000,,,1.000"));
  CHECK(!taken<pvtrt>("PVTRT,235959,01,00,2027,L,1.000,,,1.000"));
  CHECK(!taken<pvtrt>("PVTRT,235959,01,01,2027,Q,1.000,,,1.000"));
  CHECK(!taken<pvtrt>("PVTRT,235959,01,01,2027,,1.000,,,1.000"));
  CHECK(!taken<pvtrt>("PVTRT,235959,01,01,2027,L,1.000,,,-1.000"));      // an error below zero
  CHECK(!taken<pvtrt>("PVTRT,235959,01,01,2027,L,1.00,,,1.000"));        // two decimals
  CHECK(!taken<pvtrt>("PVTRT,235959,01,01,2027,L,10000000.000,,,"));     // 10 ms
  CHECK(!taken<pvtrt>("PVTRT,235959,01,01,2027,L,999999999999.000,,,")); // and far more
  CHECK(!taken<pvtrt>("PVTRT,235959,01,01,2027,L,1.000,,,1.000,"));      // a field too many
  CHECK(!taken<pvtrt>("PVTRT,235959,01,01,2027,L,1.000,,"));             // and one too few
  CHECK(!taken<pvtrt>("PVTRT,235959,257,01,2027,L,1.000,,,1.000"));      // no 1 in 8 bits
  CHECK(taken<pvtrs>("PVTRS,L,3,12,0,,200.000,1,2,0000000F"));
  CHECK(!taken<pvtrs>("PVTRS,L,3,12,0,,200.001,1,2,0000000F"));
  CHECK(!taken<pvtrs>("PVTRS,L,3,12,0,,4294967.297,1,2,0000000F")); // 1 in 32 bits
  CHECK(!taken<pvtrs>("PVTRS,L,3,12,0,,20.000,1,2,0000000G"));
  CHECK(!taken<pvtrs>("PVTRS,L,3,12,0,,20.000,1,2,F"));
  CHECK(!taken<pvtrs>("PVTRS,L,3,12,0,,20.000,4294967296,2,0000000F"));
  CHECK(!taken<pvtrx>("PVTRX,000000,1,1.000000"));
  CHECK(!taken<pvtrx>("PVTRX,000000,1,-0.500000"));
  CHECK(!taken<pvtrx>("PVTRX,000000,,0.500000"));
  CHECK(!taken<command>("PVTRC,BA^D,1"));
  CHECK(!taken<command>("PVTRC,BAUD,1^2"));
  CHECK(!taken<command>("PVTRC"));
  CHECK(!taken<pvtrt>("PVTRZ,1")); // a kind that is not known
  text_reader hat;
  CHECK_EQ(feed(hat, "!PVTRC,BAUD,OK*55\r\n"), 0);
  CHECK_EQ(hat.counters().other, 1u);
}

TEST_CASE("the gravest alarm is told, and the modes have words") {
  using namespace hatproto;
  CHECK(describe_alarms(0) == std::string_view("all is well"));
  CHECK(std::string_view(describe_alarms(hat_alarm::antenna | hat_alarm::no_gnss_pps))
            .contains("the antenna or its cable"));
  CHECK(std::string_view(describe_alarms(hat_alarm::no_gnss_pps | hat_alarm::holdover_limit))
            .contains("no pulse from GPS"));
  CHECK(std::string_view(describe_alarms(hat_alarm::efc_limit | hat_alarm::holdover_limit))
            .contains("on its own"));
  CHECK(std::string_view(describe_alarms(hat_alarm::efc_limit | hat_alarm::temperature))
            .contains("pulled"));
  CHECK(std::string_view(describe_alarms(hat_alarm::temperature)).contains("too warm"));
  CHECK(std::string_view(describe_alarms(1u << 31)).contains("does not know"));
  CHECK(describe(mode::warm_up) == std::string_view("warming up"));
  CHECK(describe(mode::acquire) == std::string_view("closing in"));
  CHECK(describe(mode::lock) == std::string_view("locked"));
  CHECK(describe(mode::holdover) == std::string_view("on its own"));
  CHECK(describe(mode::recovery) == std::string_view("coming back"));
}
