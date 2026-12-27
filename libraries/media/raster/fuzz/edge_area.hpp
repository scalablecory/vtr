// The slow, plain answer that a sweep is compared with: how much of each pixel lies within a
// shape's edges, counted on upright lines, of which each column of the picture has `lines`. On each
// the edges are put in order, and inside is where those above turn more one way than the other. It
// shares nothing with the sweep but the edges.
#pragma once

#include <algorithm>
#include <cstddef>
#include <span>
#include <vector>

#include <vtr/raster/shape.hpp>

namespace vtr::raster {

struct sweep_parts {
  // To give a sweep edges that no shape has.
  static std::span<detail::edge> edges(const shape& of) { return of.edges_.first(of.wanted_); }

  static std::vector<float> plain(const shape& of, int lines) {
    const auto wide = static_cast<std::size_t>(of.width_);
    const window& inside = of.inside_;
    std::vector<double> out(wide * static_cast<std::size_t>(of.height_));
    std::vector<const detail::edge*> beside;
    struct meeting {
      double down;
      int turn;
    };
    std::vector<meeting> found;
    for (int x = 0; x < of.width_; ++x) {
      beside.clear();
      for (std::size_t i = 0; i < of.wanted_; ++i)
        if (const auto& each = of.edges_[i]; double{each.from} < x + 1 && double{each.to} > x)
          beside.push_back(&each);
      for (int k = 0; k < lines && !beside.empty(); ++k) {
        const double across = x + (k + 0.5) / lines;
        if (across < double{inside.left} || across > double{inside.right})
          continue;
        found.clear();
        for (const auto* each : beside)
          if (across >= double{each->from} && across < double{each->to})
            found.push_back(
                {double{each->high} + (across - double{each->from}) * double{each->slope},
                 each->turn});
        std::ranges::sort(found, {}, &meeting::down);
        int turns = 0;
        double from = 0;
        for (const auto& each : found) {
          const double here = std::clamp(each.down, double{inside.top}, double{inside.bottom});
          if (turns == 0)
            from = here;
          turns += each.turn;
          for (int y = static_cast<int>(from); turns == 0 && y < here; ++y)
            out[static_cast<std::size_t>(y) * wide + static_cast<std::size_t>(x)] +=
                (std::min(here, y + 1.0) - std::max(from, double(y))) / lines;
        }
      }
    }
    return {out.begin(), out.end()};
  }
};

} // namespace vtr::raster
