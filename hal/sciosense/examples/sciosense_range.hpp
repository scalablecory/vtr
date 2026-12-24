// How far away something is, by the time that a pulse of light takes there and back. An
// AS6500 sees the pulse leave as an edge on STOP1, and the echo as one on STOP2.
#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <vtr/gpsdo/capture.hpp>
#include <vtr/sciosense/as6500.hpp>

// guide: distance
using vtr::gpsdo::tdc_raw; // an edge: `refid`, a period of the 10 MHz clock, and `stop` in it

// From one edge to a later one, in picoseconds. The converter cuts each period of its clock
// into 100,000 steps. It counts the periods up to 2^24, 1.7 s, and starts again.
inline std::int64_t picoseconds(tdc_raw from, tdc_raw to) {
  const std::int64_t periods = (to.refid - from.refid) & 0xff'ffff;
  return periods * 100'000 + to.stop - from.stop;
}

// The way to the first echo in metres, or why there is none. `fire` sends the pulse.
std::expected<double, const char*> distance(auto& tdc, auto& delay, auto fire) {
  constexpr std::int64_t longest = 10'000'000;                        // ps, there and back: 1.5 km
  constexpr double metres_per_picosecond = 299'792'458.0 / 2 * 1e-12; // light, one way of two

  fire();
  delay.wait_us(20);

  std::optional<tdc_raw> left;
  std::optional<double> metres;
  const auto read = tdc.drain([&](unsigned channel, tdc_raw edge) {
    if (channel == 1) {
      left = edge;
    } else if (channel == 2 && left && !metres) {
      const std::int64_t flight = picoseconds(*left, edge);
      if (flight >= 0 && flight <= longest) // or it is the echo of a pulse before this one
        metres = static_cast<double>(flight) * metres_per_picosecond;
    }
  });
  if (!read)
    return std::unexpected(describe(read.error()));
  if (!left)
    return std::unexpected("the converter did not see the pulse leave");
  if (!metres)
    return std::unexpected("no echo");
  return *metres;
}
// guide: end
