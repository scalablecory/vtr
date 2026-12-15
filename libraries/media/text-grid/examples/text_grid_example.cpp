// A text grid over a framebuffer in memory: a status line, a few coloured log lines, one
// long enough to wrap, then a paint. Prints the grid's rows as text and checks what it
// expects.
#include <cstdio>
#include <vector>
#include <vtr/text_grid/grid.hpp>

namespace tg = vtr::text_grid;

int main() {
  std::vector<std::byte> pixels(320 * 128 * 4);
  const tg::framebuffer_view view{pixels.data(), 320, 128, 320, tg::bgrx_8888};
  std::vector<tg::cell> cells(tg::cells_needed(view)); // 40 by 8
  tg::grid grid(view, cells);

  grid.status("vtr 10.0.2.15  up 3s", {tg::color::bright_white, tg::color::blue});
  grid.write("info ", {tg::color::green, tg::color::black});
  grid.write("dhcp: bound 10.0.2.15/24 via 10.0.2.2, lease 86400 s\n", {});
  grid.write("warn ", {tg::color::yellow, tg::color::black});
  grid.write("ntp: offset ±12 ms\n", {});
  grid.paint();

  int failures = 0;
  for (std::uint32_t r = 0; r < grid.layout().rows; ++r) {
    std::printf("%u |", r);
    for (std::uint32_t c = 0; c < grid.layout().columns; ++c) {
      const char32_t cp = tg::font_8x16::code_points[grid.at(r, c).glyph];
      std::printf("%c", cp < 0x80 ? static_cast<char>(cp) : '?');
    }
    std::printf("|\n");
  }
  // The long line wrapped once; nothing was replaced; one paint drew every row.
  failures += grid.stats().wraps == 1 ? 0 : 1;
  failures += grid.stats().replaced == 0 ? 0 : 1;
  failures += grid.stats().rows_painted == grid.layout().rows ? 0 : 1;
  std::printf("text_grid example: %s\n", failures == 0 ? "ok" : "FAILED");
  return failures;
}
