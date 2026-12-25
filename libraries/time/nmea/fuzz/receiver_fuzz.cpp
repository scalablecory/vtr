// Fuzzes nmea::receiver: the input is what comes down the wire, cut into pieces at the
// bytes 0x80 to 0xff, each of which also moves the clock and may be a pulse. A piece that
// begins with a letter is a sentence without its ends and gets them, a right checksum
// included, which a fuzzer does not guess; any other is fed as it is. Whatever has come,
// an answer is a place on the earth and a moment with a finite figure above zero.
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include <vtr/nmea/receiver.hpp>
#include <vtr/nmea/writer.hpp>

namespace {
using namespace vtr;

void check(const nmea::receiver& gps, time::instant now) {
  if (const auto at = gps.position(now)) {
    if (!(at->latitude >= -90 && at->latitude <= 90 && at->longitude >= -180 &&
          at->longitude <= 180 && at->within_metres >= 0))
      __builtin_trap();
  } else if (describe(at.error()) == std::string_view("unknown error")) {
    __builtin_trap();
  }
  if (const auto t = gps.time(now); t && !(t->good_to.finite() && t->good_to.seconds() > 0))
    __builtin_trap();
}

void feed(nmea::receiver& gps, std::string_view piece, time::instant now) {
  if (piece.empty() || piece[0] < 'A' || piece[0] > 'Z') {
    gps.feed(piece, now);
    return;
  }
  const unsigned sum = nmea::checksum(piece);
  constexpr std::string_view hex = "0123456789ABCDEF";
  const std::array<char, 5> end{'*', hex[sum >> 4], hex[sum & 15], '\r', '\n'};
  gps.feed('$', now);
  gps.feed(piece, now);
  gps.feed(std::string_view(end.data(), end.size()), now);
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  nmea::receiver gps({.released = {2026, 1, 1}});
  time::instant now{0};
  const std::string_view in(reinterpret_cast<const char*>(data), size);
  std::size_t from = 0;
  for (std::size_t i = 0; i <= size; ++i) {
    if (i < size && data[i] < 0x80)
      continue;
    feed(gps, in.substr(from, i - from), now);
    from = i + 1;
    check(gps, now);
    if (i == size)
      break;
    // 0x80 to 0xbf: up to 1.6 s later; to 0xfe: that much and a pulse; 0xff: three hours.
    const int step = data[i] & 0x3f;
    now += data[i] == 0xff ? time::seconds(10800) : time::milliseconds(25 * step);
    if (data[i] >= 0xc0 && data[i] != 0xff)
      gps.pulse(now, {.caught_within = timebase::us(5)});
    (void)gps.jumped();
    (void)gps.second(now);
  }
  return 0;
}
