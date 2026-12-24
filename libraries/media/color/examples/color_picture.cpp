// Draws the first program's two blends as an SVG picture, on a card of its own so that it
// reads the same on a light page and on a dark one.
#include <cstdio>
#include <vtr/color/color.hpp>

using namespace vtr::color;

// One blend as a row of 32 swatches, its name before it.
void row(const char* name, int y, auto from, auto to) {
  std::printf("<text x=\"16\" y=\"%d\">%s</text>\n", y + 25, name);
  for (int i = 0; i < 32; ++i) {
    const auto swatch = gamut_map<srgb>(mix(from, to, i / 31.0));
    std::printf("<rect x=\"%d\" y=\"%d\" width=\"17\" height=\"40\" fill=\"#%06x\"/>\n",
                80 + 16 * i, y, encode<b8g8r8x8>(swatch));
  }
}

int main() {
  const color<srgb> blue{0, 0, 1}, yellow{1, 1, 0};

  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 610 124\" width=\"610\" "
            "font-family=\"sans-serif\" font-size=\"15\" fill=\"#24292f\">\n"
            "<rect width=\"610\" height=\"124\" rx=\"8\" fill=\"#f3f4f6\"/>");
  row("sRGB", 16, blue, yellow);
  row("Oklch", 68, convert<oklch>(blue), convert<oklch>(yellow));
  std::puts("</svg>");
}
