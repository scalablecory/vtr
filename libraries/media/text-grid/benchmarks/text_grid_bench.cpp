// What a display sink pays per log line: writing a line's cells, painting the one row it
// changed, and painting every log row after a scroll; and, for the choice decision 0108
// made, scrolling by moving pixel rows instead (a read of the framebuffer, here in RAM
// where reads are cheap: on write-combining or uncached memory they are far slower).
// 1024 by 768 pixels, BGR 8:8:8:8: 128 by 48 cells.
#include <cstring>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/text_grid/grid.hpp>

using namespace vtr::text_grid;

namespace {
constexpr std::uint32_t width = 1024, height = 768;
constexpr std::string_view line =
    "12.345 info  http  GET /items/42 HTTP/1.1 200 0.21 ms from 10.0.2.2:51234";

struct screen {
  std::vector<std::byte> fb = std::vector<std::byte>(std::size_t{width} * height * 4);
  framebuffer_view view{fb.data(), width, height, width, bgrx_8888};
  std::vector<cell> cells = std::vector<cell>(cells_needed(view));
  grid text{view, cells};
  screen() { text.paint(); }
};
} // namespace

BENCHMARK("text_grid: write a 74-character line (cells only)", n) {
  static screen s;
  for (std::uint64_t i = 0; i < n; ++i) {
    s.text.write(line, {});
    s.text.end_line();
    vtr::bench::do_not_optimize(s.cells);
  }
}

BENCHMARK("text_grid: paint one row (128 cells, 16 pixel lines)", n) {
  static screen s;
  for (std::uint64_t i = 0; i < n; ++i) {
    s.text.status(line, {});
    s.text.paint();
    vtr::bench::do_not_optimize(s.fb);
  }
}

BENCHMARK("text_grid: a line that scrolls, then paint every row (1024x768)", n) {
  static screen s;
  for (int r = 0; r < 48; ++r) { // fill the log so each line scrolls
    s.text.write(line, {});
    s.text.end_line();
  }
  for (std::uint64_t i = 0; i < n; ++i) {
    s.text.write(line, {});
    s.text.end_line();
    s.text.paint();
    vtr::bench::do_not_optimize(s.fb);
  }
}

BENCHMARK("text_grid: the alternative, memmove 47 rows of pixels up one (RAM)", n) {
  static screen s;
  const std::size_t row_bytes = std::size_t{width} * 16 * 4;
  for (std::uint64_t i = 0; i < n; ++i) {
    std::memmove(s.fb.data() + row_bytes, s.fb.data() + 2 * row_bytes, 46 * row_bytes);
    vtr::bench::do_not_optimize(s.fb);
  }
}

// Individual pass sampling has its own clock intervals, rather than ns/op averages.
int measure_paint_passes(bool quick);

int main(int argc, char** argv) {
  if (argc == 2 && std::strcmp(argv[1], "--paint-passes") == 0)
    return measure_paint_passes(false);
  if (argc == 2 && std::strcmp(argv[1], "--paint-passes-quick") == 0)
    return measure_paint_passes(true);
  return vtr::bench::main(argc, argv);
}
