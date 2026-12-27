// A day's temperatures as a smooth line in the terminal: a character is a pixel, and the darker
// the more of it the line covers.
#include <cstddef>
#include <cstdio>
#include <vtr/raster/sweep.hpp>

namespace raster = vtr::raster;

int main() {
  // One every four hours: how far across, and how far down from the top.
  constexpr raster::place day[] = {{2, 11}, {13, 13}, {25, 11}, {36, 4},
                                   {47, 2}, {59, 7},  {70, 10}};

  static std::byte memory[8192];
  raster::shape line(72, 15, memory);
  line.stroke(day, 1.6f, raster::ends::round);

  float shares[15][72] = {};
  if (!raster::each_pixel(line, [&](int x, int y, float share) { shares[y][x] = share; }))
    return 1; // more memory is needed: line.bytes()

  constexpr const char* shades[] = {" ", "░", "▒", "▓", "█"};
  for (const auto& row : shares) {
    int end = 72; // no spaces after the line
    while (end > 0 && row[end - 1] < 0.125f)
      --end;
    for (int x = 0; x < end; ++x)
      std::printf("%s", shades[static_cast<int>(row[x] * 4 + 0.5f)]);
    std::puts("");
  }
  std::puts("  midnight   4         8          noon       4           8     midnight");
}
