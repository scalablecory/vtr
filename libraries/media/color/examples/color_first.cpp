// Blends blue into yellow twice: channel by channel, and the way an eye would.
#include <cstdio>
#include <vtr/color/color.hpp>

using namespace vtr::color;

int main() {
  const color<srgb> blue{0, 0, 1}, yellow{1, 1, 0};

  std::puts("sRGB      Oklch");
  for (const double t : {0.0, 0.25, 0.5, 0.75, 1.0}) {
    const auto flat = mix(blue, yellow, t);
    const auto vivid = mix(convert<oklch>(blue), convert<oklch>(yellow), t);
    std::printf("#%06x   #%06x\n", encode<b8g8r8x8>(flat),
                encode<b8g8r8x8>(gamut_map<srgb>(vivid)));
  }
}
