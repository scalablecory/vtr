// Picks six chart colors of one lightness by hue alone, and fits them to an sRGB screen
// two ways: each channel cut off, or the color dulled until it fits.
#include <cstdio>
#include <vtr/color/color.hpp>

using namespace vtr::color;

int main() {
  std::puts("wanted        cut off               dulled");
  for (float hue = 30; hue < 360; hue += 60) {
    // guide: fit
    const color<oklch> wanted{0.65f, 0.3f, hue}; // lightness, chroma, hue in degrees
    const auto cut = clip(convert<srgb>(wanted));
    const auto dulled = gamut_map<srgb>(wanted);
    // guide: end
    const auto a = convert<oklch>(cut), b = convert<oklch>(dulled);
    std::printf("0.65 hue %3.0f  #%06x %.2f hue %3.0f  #%06x %.2f hue %3.0f\n", double{hue},
                encode<b8g8r8x8>(cut), double{a[0]}, double{a[2]}, encode<b8g8r8x8>(dulled),
                double{b[0]}, double{b[2]});
  }
}
