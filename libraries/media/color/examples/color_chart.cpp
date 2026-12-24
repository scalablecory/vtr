// Picks six chart colors by hue alone, once at a strength that every hue has on an sRGB
// screen and once as strong as each hue goes.
#include <cstdio>
#include <vtr/color/color.hpp>

using namespace vtr::color;

// Prints a color as hex, and the lightness and chroma that the hex has.
void show(unsigned hex) {
  const auto c = convert<oklch>(decode<b8g8r8x8, srgb>(hex));
  std::printf("  #%06x   %.2f    %.2f", hex, double{c[0]}, double{c[1]});
}

int main() {
  std::puts("hue  even     light  chroma  strong   light  chroma");
  for (float hue = 30; hue < 360; hue += 60) {
    // guide: pick
    const color<oklch> even{0.65f, 0.11f, hue}; // lightness, chroma, hue in degrees
    const color<oklch> strong{0.65f, 0.30f, hue};
    const unsigned even_hex = encode<b8g8r8x8>(gamut_map<srgb>(even));
    const unsigned strong_hex = encode<b8g8r8x8>(gamut_map<srgb>(strong));
    // guide: end
    std::printf("%3.0f", double{hue});
    show(even_hex);
    show(strong_hex);
    std::puts(in_gamut(convert<srgb>(even)) ? "" : "  even does not fit");
  }
}
