// Makes brand colors readable as text: the contrast that WCAG asks for, and the nearest
// darker or lighter shade that has it.
#include <algorithm>
#include <cstdio>
#include <vtr/color/color.hpp>

using namespace vtr::color;

// guide: contrast
// WCAG 2's contrast ratio of two hex colors, from 1 (no difference) to 21 (black on white).
double contrast(unsigned a, unsigned b) {
  const double ya = convert<xyz<d65>>(decode<b8g8r8x8, srgb>(a))[1];
  const double yb = convert<xyz<d65>>(decode<b8g8r8x8, srgb>(b))[1];
  return (std::max(ya, yb) + 0.05) / (std::min(ya, yb) + 0.05);
}
// guide: end

// guide: readable
// The same hue, darker on a light background and lighter on a dark one, until its hex has
// the contrast. When no shade has it, the result is black or white.
unsigned readable(unsigned text, unsigned background, double wanted) {
  const bool dark = contrast(0xffffff, background) > contrast(0x000000, background);
  const float step = dark ? 0.005f : -0.005f;
  auto shade = convert<oklch>(decode<b8g8r8x8, srgb>(text));
  while (contrast(text, background) < wanted && (dark ? shade[0] < 1 : shade[0] > 0)) {
    shade[0] += step; // lightness
    text = encode<b8g8r8x8>(gamut_map<srgb>(shade));
  }
  return text;
}
// guide: end

int main() {
  for (const unsigned background : {0xffffffu, 0x202020u}) {
    std::printf("on #%06x\n", background);
    for (const unsigned brand : {0x767676u, 0xffb300u, 0x1e88e5u, 0xc2185bu}) {
      const unsigned text = readable(brand, background, 4.5);
      std::printf("  #%06x %5.2f   #%06x %5.2f\n", brand, contrast(brand, background), text,
                  contrast(text, background));
    }
  }

  // Every brand color of six levels a channel, on light, middling and dark backgrounds.
  int tried = 0, short_of_it = 0;
  for (const unsigned background : {0xffffffu, 0x808080u, 0x202020u})
    for (unsigned r = 0; r < 256; r += 51)
      for (unsigned g = 0; g < 256; g += 51)
        for (unsigned b = 0; b < 256; b += 51, ++tried)
          short_of_it +=
              contrast(readable(r << 16 | g << 8 | b, background, 4.5), background) < 4.5;
  std::printf("%d more: %d below 4.5\n", tried, short_of_it);
}
