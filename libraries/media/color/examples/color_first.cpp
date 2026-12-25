// Blends blue into yellow twice: channel by channel, and the way an eye would.
#include <cstdio>
#include <vtr/color/color.hpp>
#include <vtr/color/hex.hpp>

using namespace vtr::color;
using namespace vtr::color::literals;

int main() {
  const auto blue = 0x0000ff_srgb, yellow = 0xffff00_srgb;

  std::puts("sRGB      Oklch");
  for (const double t : {0.0, 0.25, 0.5, 0.75, 1.0}) {
    const auto flat = mix(blue, yellow, t);
    const auto vivid = mix(convert<oklch>(blue), convert<oklch>(yellow), t);
    std::printf("%s   %s\n", to_hex(flat).c_str(), to_hex(gamut_map<srgb>(vivid)).c_str());
  }
}
