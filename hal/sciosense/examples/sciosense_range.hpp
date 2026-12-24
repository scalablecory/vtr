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
// into 100,000 steps. The driver takes its count of periods as 24 bits: 1.7 s, then from 0.
inline std::int64_t picoseconds(tdc_raw from, tdc_raw to) {
  const std::int64_t periods = (to.refid - from.refid) & 0xff'ffff;
  return periods * 100'000 + to.stop - from.stop;
}

// The way to the first echo in metres, or why there is none. `fire` sends the pulse.
std::expected<double, const char*> distance(auto& tdc, auto& delay, auto fire) {
  constexpr std::int64_t longest = 10'000'000;                        // ps, there and back: 1.5 km
  constexpr double metres_per_picosecond = 299'792'458.0 / 2 * 1e-12; // light, one way of two
  constexpr const char* flooded = "too many edges: stray light, or a fault on the data line";

  // Edges that came since the last shot do not belong to this one.
  const auto emptied = tdc.drain([](unsigned, tdc_raw) {});
  if (!emptied)
    return std::unexpected(describe(emptied.error()));
  if (emptied->full != 0)
    return std::unexpected(flooded);

  fire();
  delay.wait_us(20);

  std::optional<tdc_raw> left;
  std::optional<double> metres;
  const auto read = tdc.drain([&](unsigned input, tdc_raw edge) { // the first of STOP1 comes first
    if (input == 1 && !left) {
      left = edge;
    } else if (input == 2 && left && !metres) {
      const std::int64_t flight = picoseconds(*left, edge);
      if (flight >= 0 && flight <= longest) // or it came before the pulse
        metres = static_cast<double>(flight) * metres_per_picosecond;
    }
  });
  if (!read)
    return std::unexpected(describe(read.error()));
  if (read->full != 0)
    return std::unexpected(flooded);
  if (!left)
    return std::unexpected("the converter did not see the pulse leave");
  if (!metres)
    return std::unexpected("no echo");
  return *metres;
}
// guide: end
