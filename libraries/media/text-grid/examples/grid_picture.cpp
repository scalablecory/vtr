// Writes the first program's screen, pixel for pixel, as an SVG picture.
#include <cstdio>
#include <vector>
#include <vtr/text_grid/grid.hpp>

using namespace vtr::text_grid;

int main() {
  const int width = 480, height = 160;
  std::vector<std::byte> pixels(width * height * 3);
  const framebuffer_view view{
      pixels.data(), width, height, width, {0x0000ff, 0x00ff00, 0xff0000, 3}};
  std::vector<cell> cells(cells_needed(view));
  grid screen(view, cells);
  screen.status(" greenhouse  21.4 °C  up 3 days", {color::bright_white, color::blue});
  screen.write("06:00 ", {color::bright_black});
  screen.write("vents open to 40 %\n", {});
  screen.write("06:12 ", {color::bright_black});
  screen.write("pump 2 started\n", {color::bright_green});
  screen.write("06:13 ", {color::bright_black});
  screen.write("pump 2 draws 9.1 A, twice as much as yesterday: is the filter clogged?\n",
               {color::bright_yellow});
  screen.write("06:14 ", {color::bright_black});
  screen.write(" pump 2 stopped ", {color::bright_white, color::red});
  screen.write("\n┌─ today ──────┬──────────────┐\n", {color::cyan});
  screen.write("│ water 41 l ↑ │ sun 0.2 h  ↓ │\n", {color::cyan});
  screen.write("└──────────────┴──────────────┘\n", {color::cyan});
  screen.paint();

  const auto at = [&](int x, int y) {
    const std::byte* p = &pixels[3 * (y * width + x)];
    return rgb{std::uint8_t(p[0]), std::uint8_t(p[1]), std::uint8_t(p[2])};
  };
  const rgb black = palette[0];
  std::printf("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"-12 -12 %d %d\" width=\"%d\" "
              "shape-rendering=\"crispEdges\">\n"
              "<rect x=\"-12\" y=\"-12\" width=\"%d\" height=\"%d\" rx=\"6\" "
              "fill=\"#%02x%02x%02x\"/>\n",
              width + 24, height + 24, width + 24, width + 24, height + 24, black.red, black.green,
              black.blue);
  // For each colour one path: every run of its pixels, a line of pixels at a time.
  for (const rgb& ink : palette) {
    bool any = false;
    for (int y = 0; y < height; ++y)
      for (int x = 0, end; x < width; x = end) {
        end = x + 1;
        if (ink == black || at(x, y) != ink)
          continue;
        while (end < width && at(end, y) == ink)
          ++end;
        if (!any)
          std::printf("<path stroke=\"#%02x%02x%02x\" d=\"", ink.red, ink.green, ink.blue);
        any = true;
        std::printf("M%d %d.5h%d", x, y, end - x);
      }
    if (any)
      std::puts("\"/>");
  }
  std::puts("</svg>");
}
