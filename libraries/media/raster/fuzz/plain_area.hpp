// The slow, plain answer that the fuzz target compares an area with: the curves as polygons of many
// short pieces, and for each place of a fine grid how often they go around it.
#pragma once

#include <cstddef>
#include <span>
#include <vector>

#include <vtr/raster/curve.hpp>

namespace plain {
namespace raster = vtr::raster;

// The way around the area between two curves, as raster::shape::between closes it.
inline std::vector<raster::place> around(std::span<const raster::place> one,
                                         std::span<const raster::place> other) {
  std::vector<raster::place> out;
  constexpr int pieces = 64;
  const raster::smooth there(one), back(other);
  for (std::size_t i = 0; i + 1 < one.size(); ++i)
    for (int k = 0; k <= pieces && !(one[i] == one[i + 1]); ++k)
      out.push_back(there.at(i, static_cast<float>(k) / pieces).at);
  out.push_back(one.back());
  for (std::size_t i = other.size() - 1; i > 0; --i)
    for (int k = pieces; k >= 0 && !(other[i] == other[i - 1]); --k)
      out.push_back(back.at(i - 1, static_cast<float>(k) / pieces).at);
  out.push_back(other.front());
  return out;
}

// The share of `grid` x `grid` places in each pixel that a way around them encloses.
inline std::vector<float> inside(const std::vector<raster::place>& way, int wide, int high,
                                 int grid) {
  std::vector<float> out(static_cast<std::size_t>(wide * high));
  std::vector<int> turns(static_cast<std::size_t>(high * grid) + 1); // on one upright line
  for (int column = 0; column < wide * grid; ++column) {
    const double x = (column + 0.5) / grid;
    turns.assign(turns.size(), 0);
    for (std::size_t i = 0; i < way.size(); ++i) {
      const auto &a = way[i], &b = way[(i + 1) % way.size()];
      const double ax = double{a.across}, bx = double{b.across};
      if ((ax <= x) == (bx <= x))
        continue;
      const double y = double{a.down} + (double{b.down} - double{a.down}) * (x - ax) / (bx - ax);
      // The first place of the grid below it.
      const double row = y * grid + 0.5;
      const int first = row <= 0 ? 0 : row >= high * grid ? high * grid : static_cast<int>(row);
      turns[static_cast<std::size_t>(first)] += ax < bx ? 1 : -1;
    }
    int now = 0;
    for (int row = 0; row < high * grid; ++row) {
      now += turns[static_cast<std::size_t>(row)];
      if (now != 0)
        out[static_cast<std::size_t>(row / grid * wide + column / grid)] +=
            1.0f / static_cast<float>(grid * grid);
    }
  }
  return out;
}

} // namespace plain
