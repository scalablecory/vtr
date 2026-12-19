// Samples individual synchronous paint passes; setup and log writes are not timed.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/text_grid/grid.hpp>

namespace {
using namespace vtr::text_grid;
using clock_type = std::chrono::steady_clock;
constexpr std::string_view sample_line =
    "12.345 info  http  GET /items/42 HTTP/1.1 200 0.21 ms from 10.0.2.2:51234";

struct sample {
  double maximum_ns = 0;
  std::uint32_t passes = 0;
};

sample paint(grid& text, std::uint32_t limit) {
  sample result;
  while (text.dirty()) {
    if (result.passes == limit) {
      std::fprintf(stderr, "paint did not complete within its pass bound\n");
      std::exit(1);
    }
    const auto start = clock_type::now();
    const bool more = text.paint_pass();
    const auto end = clock_type::now();
    if (more != text.dirty()) {
      std::fprintf(stderr, "paint_pass return disagrees with dirty state\n");
      std::exit(1);
    }
    result.maximum_ns =
        std::max(result.maximum_ns, std::chrono::duration<double, std::nano>(end - start).count());
    ++result.passes;
  }
  if (result.passes == 0) {
    std::fprintf(stderr, "measurement had no dirty rows\n");
    std::exit(1);
  }
  return result;
}

void measure(std::uint32_t width, std::uint32_t height, std::uint32_t repetitions) {
  std::vector<std::byte> pixels(std::size_t{width} * height * 4);
  framebuffer_view view{pixels.data(), width, height, width, bgrx_8888};
  std::vector<cell> cells(cells_needed(view));
  grid text(view, cells);
  const auto first = paint(text, 2 * text.passes_per_screen());
  for (std::uint32_t row = 0; row < text.log_rows(); ++row) {
    text.write(sample_line, {});
    text.end_line();
  }
  text.paint();
  double maximum_ns = 0;
  std::uint32_t passes = 0;
  for (std::uint32_t repeat = 0; repeat < repetitions; ++repeat) {
    text.write(sample_line, {});
    text.end_line();
    const auto observed = paint(text, text.passes_per_screen());
    maximum_ns = std::max(maximum_ns, observed.maximum_ns);
    passes += observed.passes;
    vtr::bench::do_not_optimize(pixels);
  }
  std::printf("%ux%u scale=%u first_passes=%u first_max_ns=%.0f "
              "scroll_passes=%u scroll_max_ns=%.0f\n",
              width, height, text.layout().scale, first.passes, first.maximum_ns, passes,
              maximum_ns);
}
} // namespace

int measure_paint_passes(bool quick) {
  vtr::bench::print_header(-1, 1);
  const std::uint32_t repetitions = quick ? 1 : 20;
  std::printf("# individual passes: maximum observed; %u scroll repaints per size\n"
              "# first paint sampled once; steady_clock overhead included; ordinary RAM\n",
              repetitions);
  measure(800, 600, repetitions);
  measure(1024, 768, repetitions);
  measure(1920, 1080, repetitions);
  measure(2560, 1440, repetitions);
  measure(3840, 2160, repetitions);
  return 0;
}
