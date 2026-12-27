// What the tests and the fuzz target compare a shape with: its shares as a picture, and the same
// counted plainly by the definition of a stroke with round ends, every place nearer to the curve
// than half its width.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>
#include <vector>

#include <vtr/raster/sweep.hpp>

namespace shares {
namespace raster = vtr::raster;
using places = std::vector<raster::place>;

// A shape with the memory that it asked for: `draw` is called with one that counts, then with it.
struct drawn {
  std::vector<std::byte> memory;
  raster::shape of;

  template <class Draw>
  drawn(int width, int height, Draw draw) : of(width, height) {
    draw(of);
    memory.resize(of.bytes());
    of.use(width, height, memory);
    draw(of);
  }
};

// The share of each pixel, row by row, from the column `begin` on.
inline std::vector<float> of(raster::shape& shape, int begin = 0) {
  const auto wide = static_cast<std::size_t>(shape.width());
  std::vector<float> out(wide * static_cast<std::size_t>(shape.height()));
  for (raster::sweep column(shape, begin); column.next();)
    for (int y = column.rows().first; y < column.rows().end; ++y)
      out[static_cast<std::size_t>(y) * wide + static_cast<std::size_t>(column.x())] =
          column.share(y);
  return out;
}

inline double sum(const std::vector<float>& of) {
  double all = 0;
  for (const float each : of)
    all += double{each};
  return all;
}
inline double farthest(const std::vector<float>& a, const std::vector<float>& b) {
  double out = 0;
  for (std::size_t i = 0; i < a.size(); ++i)
    out = std::max(out, std::fabs(double{a[i]} - double{b[i]}));
  return out;
}

// The share of a grid of `grid` x `grid` places in each pixel that are nearer to the curve than
// half the width. The curve is taken in `pieces` straight ones between two places.
inline std::vector<float> near_to(std::span<const raster::place> through, double width, int wide,
                                  int high, int grid = 40, int pieces = 50) {
  const raster::smooth curve(through);
  places fine;
  for (std::size_t i = 0; i + 1 < through.size(); ++i)
    for (int k = 0; k <= pieces && !(through[i] == through[i + 1]); ++k)
      fine.push_back(curve.at(i, static_cast<float>(k) / static_cast<float>(pieces)).at);
  if (fine.empty())
    fine = {through[0], through[0]};
  std::vector<float> out(static_cast<std::size_t>(wide * high));
  const auto from_piece = [&fine](std::size_t i, double px, double py) {
    const double ax = double{fine[i].across}, ay = double{fine[i].down};
    const double dx = double{fine[i + 1].across} - ax, dy = double{fine[i + 1].down} - ay;
    const double long2 = dx * dx + dy * dy;
    const double part =
        long2 == 0 ? 0 : std::clamp(((px - ax) * dx + (py - ay) * dy) / long2, 0.0, 1.0);
    return std::hypot(px - ax - part * dx, py - ay - part * dy);
  };
  for (int y = 0; y < high; ++y)
    for (int x = 0; x < wide; ++x) {
      std::vector<std::size_t> beside; // the pieces that can reach this pixel
      for (std::size_t i = 0; i + 1 < fine.size(); ++i)
        if (from_piece(i, x + 0.5, y + 0.5) < width / 2 + 0.75)
          beside.push_back(i);
      int count = 0;
      for (int j = 0; j < grid * grid && !beside.empty(); ++j) {
        const double px = x + (j % grid + 0.5) / grid, py = y + (j / grid + 0.5) / grid;
        count += std::ranges::any_of(
            beside, [&](std::size_t i) { return from_piece(i, px, py) < width / 2; });
      }
      out[static_cast<std::size_t>(y * wide + x)] =
          static_cast<float>(count) / static_cast<float>(grid * grid);
    }
  return out;
}

} // namespace shares
