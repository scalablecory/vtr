// Makes the tints of a brand color, from the color itself to nearly white.
#include <cstdio>
#include <limits>
#include <vtr/color/color.hpp>
#include <vtr/color/hex.hpp>

using namespace vtr::color;
using namespace vtr::color::literals;

int main() {
  for (const auto given : {0xc2185b_srgb, 0x1e88e5_srgb, 0x43a047_srgb}) {
    // guide: tints
    const auto brand = convert<oklch>(given);
    auto white = convert<oklch>(0xffffff_srgb);
    white[2] = std::numeric_limits<float>::quiet_NaN(); // white has no hue: keep the brand's
    for (const double t : {0.0, 0.2, 0.4, 0.6, 0.8})
      std::printf(" %s", to_hex(gamut_map<srgb>(mix(brand, white, t))).c_str());
    // guide: end
    std::puts("");
  }
}
