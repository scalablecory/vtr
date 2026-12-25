// A surface framed by one line of pixels on every side that drawing must never touch: the
// canvas tests' check of clipping at each edge.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>
#include <vtr/canvas/surface.hpp>

namespace vtr::canvas::testing {

// `width` by `height` pixels of `ground`, inside a frame of `guard` pixels one wide: the
// surface sees only the inside, its stride width + 2.
struct frame {
  static constexpr std::uint32_t ground = 0x0a0b0c;
  static constexpr std::uint32_t guard = 0xdeadbe;
  std::uint32_t width, height;
  std::vector<std::uint32_t> pixels; // the frame and the inside, line by line
  surface canvas;                    // over the inside

  frame(std::uint32_t w, std::uint32_t h)
      : width(w), height(h), pixels(std::size_t{w + 2} * (h + 2), guard) {
    for (std::uint32_t y = 0; y < h; ++y)
      for (std::uint32_t x = 0; x < w; ++x)
        pixels[(std::size_t{y} + 1) * (w + 2) + x + 1] = ground;
    canvas = surface(std::span(pixels).subspan(w + 3), w, h, w + 2);
  }
  // Whether every frame pixel is still the guard.
  [[nodiscard]] bool border_untouched() const {
    for (std::uint32_t y = 0; y < height + 2; ++y)
      for (std::uint32_t x = 0; x < width + 2; ++x) {
        const bool inside = x >= 1 && x <= width && y >= 1 && y <= height;
        if (!inside && pixels[std::size_t{y} * (width + 2) + x] != guard)
          return false;
      }
    return true;
  }
  // How many pixels inside are `c`.
  [[nodiscard]] std::uint32_t count(std::uint32_t c) const {
    std::uint32_t n = 0;
    for (std::uint32_t y = 0; y < height; ++y)
      for (std::uint32_t x = 0; x < width; ++x)
        n += canvas.at(static_cast<std::int32_t>(x), static_cast<std::int32_t>(y)) == c ? 1 : 0;
    return n;
  }
};

} // namespace vtr::canvas::testing
