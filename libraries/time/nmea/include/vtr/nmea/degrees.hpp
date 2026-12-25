// A coordinate as the number that a map takes: degrees, south and west negative. In a
// header of its own, because it is the only floating point of the decoders.
#pragma once

#include <vtr/nmea/fields.hpp>

namespace vtr::nmea {

// `sent` in degrees, to a billionth of one (a tenth of a millimetre on the ground).
[[nodiscard]] constexpr double degrees(const coordinate& sent) noexcept {
  return static_cast<double>(sent.nanodegrees()) / 1e9;
}

} // namespace vtr::nmea
