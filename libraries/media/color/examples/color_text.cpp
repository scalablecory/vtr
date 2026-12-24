// Makes brand colors readable as text on white: the contrast that WCAG asks for, and the
// nearest darker shade that has it.
#include <algorithm>
#include <cstdio>
#include <vtr/color/color.hpp>

using namespace vtr::color;

// guide: contrast
// WCAG 2's contrast ratio, from 1 (no difference) to 21 (black on white).
double contrast(color<srgb> a, color<srgb> b) {
  const double ya = convert<xyz<d65>>(a)[1], yb = convert<xyz<d65>>(b)[1];
  return (std::max(ya, yb) + 0.05) / (std::min(ya, yb) + 0.05);
}
// guide: end

// guide: readable
// The same hue, darkened until it reaches `wanted` on `background`.
color<srgb> readable(color<srgb> text, color<srgb> background, double wanted) {
  auto shade = convert<oklch>(text);
  while (contrast(text, background) < wanted && shade[0] > 0) {
    shade[0] -= 0.005f; // lightness
    text = gamut_map<srgb>(shade);
  }
  return text;
}
// guide: end

int main() {
  const color<srgb> white{1, 1, 1};
  std::puts("brand    on white   text      on white");
  for (const unsigned brand : {0x767676u, 0xffb300u, 0x00bcd4u, 0xff5722u}) {
    const auto c = decode<b8g8r8x8, srgb>(brand);
    const unsigned text = encode<b8g8r8x8>(readable(c, white, 4.5));
    std::printf("#%06x  %5.2f      #%06x   %5.2f\n", brand, contrast(c, white), text,
                contrast(decode<b8g8r8x8, srgb>(text), white)); // as a screen gets it
  }
}
