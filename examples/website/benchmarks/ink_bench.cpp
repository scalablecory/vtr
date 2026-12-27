// What a step of a knob costs in the picture of Contour's page, as page/curve_ink.js makes it: the
// fan of gray lines stays, and Contour's line, the simple boost's, the area between them and the
// dashed line are all a little higher or lower than before. From the voices up the two lines are
// one, as on the page. And a step of the moving line, which changes a quarter of the columns. At
// the picture's size on a screen of one pixel for each of the page's, and of two. What each part
// costs is libraries/media/raster/benchmarks. The program and the module for a browser are of this
// source.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/bench/bench.hpp>
#include <vtr/fmath/fmath.hpp>

#include "../ink/picture.hpp"

namespace {
namespace raster = vtr::raster;

constexpr int most_wide = 2326, most_high = 864;
constexpr std::size_t edges = 1 << 16, places = 361; // of page/contour_chart.js
alignas(4) std::byte memory[ink::picture::bytes_for(most_wide, most_high, edges)];
using curve = std::array<raster::place, places>;

// A hill, as a chart of loudness has one, in a picture of this size.
curve hill(double height, int wide, int high) {
  curve out;
  for (std::size_t i = 0; i < places; ++i) {
    const double part = static_cast<double>(i) / (places - 1), far = (part - 0.3) * 5;
    out[i] = {static_cast<float>(part * wide),
              static_cast<float>((0.7 - height * vtr::fmath::exp(-far * far)) * high)};
  }
  return out;
}

template <int Scale>
struct page {
  static constexpr int wide = most_wide / 2 * Scale, high = most_high / 2 * Scale;
  using two = std::array<curve, 2>; // of one line, at two settings
  const two own{hill(0.5, wide, high), hill(0.51, wide, high)};
  const two boost{hill(0.4, wide, high), hill(0.408, wide, high)};
  const two deep{hill(0.3, wide, high), hill(0.306, wide, high)};
  ink::picture picture;

  page() {
    std::ranges::fill(memory, std::byte{0});
    const std::size_t bytes = ink::picture::bytes_for(wide, high, edges);
    picture.size(wide, high, std::span(memory).first(bytes));
    picture.ground(0xfaf4f3);
    for (int line = 1; line < 8; ++line) {
      const auto at = static_cast<float>(line * high) / 8;
      picture.line(false, at, at + Scale, 0xe0dbda);
    }
    picture.prepare({0xc63b00, 0.16f});
    for (int i = 0; i < 10; ++i)
      lay(hill(0.05 * i, wide, high), Scale, 0x9a8f8c, {});
    picture.settle();
  }
  void lay(const curve& through, float width, std::uint32_t color, raster::dashes pattern) {
    picture.over().clear();
    picture.over().stroke(through, width, raster::ends::flat, pattern);
    picture.lay(picture.over(), {color, 1});
  }
  void draw(const curve& one, const curve& other, int begin, int end) {
    picture.under().clear();
    picture.under().between(one, other);
    picture.over().clear();
    picture.over().stroke(one, 3 * Scale, raster::ends::round);
    picture.draw({0xc63b00, 1}, begin, end);
    if (!picture.over().fits() || !picture.under().fits())
      __builtin_trap();
    vtr::bench::do_not_optimize(picture.changed());
    vtr::bench::clobber();
  }
  void knob(std::uint64_t n) {
    n = vtr::bench::size(std::min<std::uint64_t>(n, 5), n);
    for (std::uint64_t i = 0; i < n; ++i) {
      picture.clear_middle();
      lay(boost[i % 2], 2 * Scale, 0x221410, {});
      lay(deep[i % 2], 2 * Scale, 0xa03000, {7 * Scale, 5 * Scale});
      draw(own[i % 2], boost[i % 2], 0, wide);
    }
  }
  void moving(std::uint64_t n) {
    n = vtr::bench::size(std::min<std::uint64_t>(n, 5), n);
    draw(own[1], boost[0], 0, wide);
    for (std::uint64_t i = 0; i < n; ++i)
      draw(own[i % 2], boost[0], wide / 4, wide / 2);
  }
};
} // namespace

BENCHMARK("ink: a knob's step, 1163 x 432", n) { page<1>().knob(n); }
BENCHMARK("ink: a moving line's step, 1163 x 432", n) { page<1>().moving(n); }
BENCHMARK("ink: a knob's step, 2326 x 864", n) { page<2>().knob(n); }
BENCHMARK("ink: a moving line's step, 2326 x 864", n) { page<2>().moving(n); }

VTR_BENCH_MAIN
