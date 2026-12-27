// A chart's shapes at the size of the website's page of Contour, on a screen of one pixel for each
// of the page's and of two: a thick line, ten thin ones in one shape, a dashed line, and the area
// between two curves. Each in four parts, of which one holds the one before it, so that the
// difference is a phase's time:
//
//   edges      the shape made: the curve's steps and their edges
//   slices     a sweep to its end that only cuts the columns and adds up what each slice covers
//   shares     the same, and the sums made into shares: the whole sweep
//   mixed      the same, and the color mixed into the picture by each share
//
// The program and the module for a browser are of this source.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/bench/bench.hpp>
#include <vtr/canvas/light.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/raster/sweep.hpp>

namespace vtr::raster {
// Goes over a shape's columns without making shares.
struct sweep_parts {
  static int cut(shape& of) {
    int rows = 0;
    for (sweep each(of); each.x_ + 1 < each.width_;) {
      each.wipe();
      ++each.x_;
      if (each.slices())
        rows += each.high_ - each.low_;
    }
    return rows;
  }
};
} // namespace vtr::raster

namespace {
namespace raster = vtr::raster;

constexpr int most_wide = 2326, most_high = 864;
constexpr std::size_t places = 81; // of a curve on the page
alignas(4) std::byte memory[raster::bytes_for(most_wide, most_high, 1 << 16)];
std::uint32_t pixels[most_wide * most_high];

// Hills as a chart of loudness has them, for a picture of 1163 x 432 times `Scale`.
template <int Scale>
struct chart {
  static constexpr int wide = most_wide / 2 * Scale, high = most_high / 2 * Scale;
  using curve = std::array<raster::place, places>;
  curve top, bottom;
  std::array<curve, 10> fan;

  chart() {
    const auto hill = [](double height) {
      curve out;
      for (std::size_t i = 0; i < places; ++i) {
        const double part = static_cast<double>(i) / (places - 1), far = (part - 0.3) * 5;
        const double down = 0.7 - height * vtr::fmath::exp(-far * far);
        out[i] = {static_cast<float>(part * wide), static_cast<float>(down * high)};
      }
      return out;
    };
    top = hill(0.55);
    bottom = hill(0.1);
    for (std::size_t i = 0; i < fan.size(); ++i)
      fan[i] = hill(0.12 + 0.04 * static_cast<double>(i));
  }
};
template <int Scale>
const chart<Scale> chart_of;

template <int Scale>
void thick_line(raster::shape& of) {
  of.stroke(chart_of<Scale>.top, 3 * Scale, raster::ends::round);
}
template <int Scale>
void ten_thin_lines(raster::shape& of) {
  for (const auto& each : chart_of<Scale>.fan)
    of.stroke(each, Scale);
}
template <int Scale>
void dashed_line(raster::shape& of) {
  of.stroke(chart_of<Scale>.top, 2 * Scale, raster::ends::flat, {7 * Scale, 5 * Scale});
}
template <int Scale>
void area(raster::shape& of) {
  of.between(chart_of<Scale>.top, chart_of<Scale>.bottom);
}

enum class part { edges, slices, shares, mixed };

template <int Scale, part Of>
void measure(void (*draw)(raster::shape&), std::uint64_t n) {
  using sized = chart<Scale>;
  raster::shape shape(sized::wide, sized::high, memory);
  draw(shape);
  if (!shape.fits())
    __builtin_trap();
  std::fill_n(pixels, sized::wide * sized::high, 0xfaf4f3u);
  n = vtr::bench::size(std::min<std::uint64_t>(n, 5), n);
  for (std::uint64_t i = 0; i < n; ++i) {
    if constexpr (Of == part::edges) {
      shape.clear();
      draw(shape);
      vtr::bench::do_not_optimize(shape.bytes());
    } else if constexpr (Of == part::slices) {
      vtr::bench::do_not_optimize(raster::sweep_parts::cut(shape));
    } else if constexpr (Of == part::shares) {
      int rows = 0;
      for (raster::sweep column(shape); column.next();)
        rows += column.rows().end - column.rows().first;
      vtr::bench::do_not_optimize(rows);
    } else {
      const bool drawn = raster::each_pixel(shape, [&](int x, int y, float share) {
        auto& at = pixels[y * sized::wide + x];
        at = vtr::canvas::mix_light(at, 0xc63b00, static_cast<unsigned>(share * 255 + 0.5f));
      });
      vtr::bench::do_not_optimize(drawn);
    }
    vtr::bench::clobber();
  }
}
} // namespace

// clang-format off
#define PART(shape, words, scale, size, of)                                                        \
  BENCHMARK("raster: " words ", " size ": " #of, n) { measure<scale, part::of>(shape<scale>, n); }
PART(thick_line, "thick line", 1, "1163 x 432", edges)
PART(thick_line, "thick line", 1, "1163 x 432", slices)
PART(thick_line, "thick line", 1, "1163 x 432", shares)
PART(thick_line, "thick line", 1, "1163 x 432", mixed)
PART(ten_thin_lines, "ten thin lines", 1, "1163 x 432", edges)
PART(ten_thin_lines, "ten thin lines", 1, "1163 x 432", slices)
PART(ten_thin_lines, "ten thin lines", 1, "1163 x 432", shares)
PART(ten_thin_lines, "ten thin lines", 1, "1163 x 432", mixed)
PART(dashed_line, "dashed line", 1, "1163 x 432", edges)
PART(dashed_line, "dashed line", 1, "1163 x 432", slices)
PART(dashed_line, "dashed line", 1, "1163 x 432", shares)
PART(dashed_line, "dashed line", 1, "1163 x 432", mixed)
PART(area, "area", 1, "1163 x 432", edges)
PART(area, "area", 1, "1163 x 432", slices)
PART(area, "area", 1, "1163 x 432", shares)
PART(area, "area", 1, "1163 x 432", mixed)
PART(thick_line, "thick line", 2, "2326 x 864", edges)
PART(thick_line, "thick line", 2, "2326 x 864", slices)
PART(thick_line, "thick line", 2, "2326 x 864", shares)
PART(thick_line, "thick line", 2, "2326 x 864", mixed)
PART(ten_thin_lines, "ten thin lines", 2, "2326 x 864", edges)
PART(ten_thin_lines, "ten thin lines", 2, "2326 x 864", slices)
PART(ten_thin_lines, "ten thin lines", 2, "2326 x 864", shares)
PART(ten_thin_lines, "ten thin lines", 2, "2326 x 864", mixed)
PART(dashed_line, "dashed line", 2, "2326 x 864", edges)
PART(dashed_line, "dashed line", 2, "2326 x 864", slices)
PART(dashed_line, "dashed line", 2, "2326 x 864", shares)
PART(dashed_line, "dashed line", 2, "2326 x 864", mixed)
PART(area, "area", 2, "2326 x 864", edges)
PART(area, "area", 2, "2326 x 864", slices)
PART(area, "area", 2, "2326 x 864", shares)
PART(area, "area", 2, "2326 x 864", mixed)
// clang-format on

VTR_BENCH_MAIN
