// Makes the tints of a brand color, from the color itself to nearly white.
#include <cstdio>
#include <limits>
#include <vtr/color/color.hpp>

using namespace vtr::color;

int main() {
  for (const unsigned hex : {0xc2185bu, 0x1e88e5u, 0x43a047u}) {
    // guide: tints
    const auto brand = convert<oklch>(decode<b8g8r8x8, srgb>(hex));
    auto white = convert<oklch>(color<srgb>{1, 1, 1});
    white[2] = std::numeric_limits<float>::quiet_NaN(); // white has no hue: keep the brand's
    for (const double t : {0.0, 0.2, 0.4, 0.6, 0.8})
      std::printf(" #%06x", encode<b8g8r8x8>(gamut_map<srgb>(mix(brand, white, t))));
    // guide: end
    std::puts("");
  }
}
