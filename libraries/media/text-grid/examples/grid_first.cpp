// Draws a screen of text into plain memory, and saves it as a picture: screen.ppm.
#include <cstdio>
#include <vector>
#include <vtr/text_grid/grid.hpp>

using namespace vtr::text_grid;

int main() {
  // A screen: 480 by 160 pixels, a byte each for red, green and blue.
  const int width = 480, height = 160;
  std::vector<std::byte> pixels(width * height * 3);
  const framebuffer_view view{
      pixels.data(), width, height, width, {0x0000ff, 0x00ff00, 0xff0000, 3}};

  std::vector<cell> cells(cells_needed(view)); // 60 by 10 characters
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

  std::FILE* file = std::fopen("screen.ppm", "wb");
  if (!file)
    return 1;
  std::fprintf(file, "P6 %d %d 255\n", width, height);
  const auto written = std::fwrite(pixels.data(), 1, pixels.size(), file);
  if (std::fclose(file) != 0 || written != pixels.size())
    return 1;
  std::printf("screen.ppm: %u by %u characters\n", screen.layout().columns, screen.layout().rows);
}
