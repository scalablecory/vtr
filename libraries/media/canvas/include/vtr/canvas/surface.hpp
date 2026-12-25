// A canvas in memory: `surface`, a view of 32-bit pixels 0x00RRGGBB (sRGB) that the caller
// owns, with a clip rectangle; `rect`, a rectangle of whole pixels; and the solid fills.
// Every drawing call writes only pixels inside the surface's clip, which is inside its size,
// whatever the coordinates it is given (negative, past the edge, empty). Shapes are in
// shapes.hpp, text in text.hpp, and the copy to a framebuffer of any pixel format in
// present.hpp. Header only, no allocation, one core.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/canvas/light.hpp>

namespace vtr::canvas {

// A colour: 0xRRGGBB, sRGB, 8 bits a channel (the top byte is 0).
using color = std::uint32_t;

// A rectangle of pixels: its left and top edges and its size. Empty when either size is
// not above 0.
struct rect {
  std::int32_t left = 0, top = 0, width = 0, height = 0;

  [[nodiscard]] constexpr bool empty() const noexcept { return width <= 0 || height <= 0; }
  // The edges past the last column and line; for a rectangle whose sums fit in 32 bits (one
  // intersected with a surface's bounds does), as unite and grown also need.
  [[nodiscard]] constexpr std::int32_t right() const noexcept { return left + width; }
  [[nodiscard]] constexpr std::int32_t bottom() const noexcept { return top + height; }
  // The part of this rectangle inside `other` (empty when they do not meet). Edges are
  // summed in 64 bits, so any 32-bit corner and size is taken as it is.
  [[nodiscard]] constexpr rect intersect(const rect& other) const noexcept {
    const std::int32_t x = std::max(left, other.left), y = std::max(top, other.top);
    const std::int64_t r =
        std::min(std::int64_t{left} + width, std::int64_t{other.left} + other.width);
    const std::int64_t b =
        std::min(std::int64_t{top} + height, std::int64_t{other.top} + other.height);
    if (empty() || other.empty() || r <= x || b <= y)
      return {x, y, 0, 0};
    return {x, y, static_cast<std::int32_t>(r - x), static_cast<std::int32_t>(b - y)};
  }
  // The smallest rectangle holding both (an empty one adds nothing).
  [[nodiscard]] constexpr rect unite(const rect& other) const noexcept {
    if (other.empty())
      return *this;
    if (empty())
      return other;
    const std::int32_t x = std::min(left, other.left), y = std::min(top, other.top);
    return {x, y, std::max(right(), other.right()) - x, std::max(bottom(), other.bottom()) - y};
  }
  // This rectangle grown by `by` pixels on every side (shrunk when negative).
  [[nodiscard]] constexpr rect grown(std::int32_t by) const noexcept {
    return {left - by, top - by, width + 2 * by, height + 2 * by};
  }
  friend constexpr bool operator==(const rect&, const rect&) = default;
};

// Pixels the caller owns: `height` lines of `width`, each `stride` pixels after the one
// before. The memory must outlive the surface and is read as well as written (blending), so
// it is RAM, not a framebuffer that is slow to read (present.hpp copies to one).
class surface {
public:
  // An empty surface: nothing is drawn.
  constexpr surface() noexcept = default;
  // Over `pixels`, which must hold (height - 1) * stride + width pixels and outlive the
  // surface; stride is at least width (a smaller one is taken as width). A span too small
  // for that, a zero side or one past max_side gives an empty surface.
  constexpr surface(std::span<std::uint32_t> pixels, std::uint32_t width, std::uint32_t height,
                    std::uint32_t stride) noexcept
      : stride_(stride < width ? width : stride) {
    const std::uint64_t needed = height == 0 ? 0 : (std::uint64_t{height} - 1) * stride_ + width;
    if (width == 0 || height == 0 || width > max_side || height > max_side ||
        pixels.size() < needed)
      return;
    base_ = pixels.data();
    width_ = width;
    height_ = height;
    clip_ = bounds();
  }

  // The largest side a surface takes, so that coordinates stay well inside 32 bits.
  static constexpr std::uint32_t max_side = 1u << 15;

  [[nodiscard]] constexpr std::uint32_t width() const noexcept { return width_; }
  [[nodiscard]] constexpr std::uint32_t height() const noexcept { return height_; }
  [[nodiscard]] constexpr std::uint32_t stride() const noexcept { return stride_; }
  [[nodiscard]] constexpr rect bounds() const noexcept {
    return {0, 0, static_cast<std::int32_t>(width_), static_cast<std::int32_t>(height_)};
  }
  // Where drawing may write: the bounds, or less after set_clip.
  [[nodiscard]] constexpr const rect& clip() const noexcept { return clip_; }
  // Draws only inside `area` (and the bounds) from now on.
  constexpr void set_clip(const rect& area) noexcept { clip_ = area.intersect(bounds()); }
  constexpr void reset_clip() noexcept { clip_ = bounds(); }

  // Line `row`'s first pixel; `row` below height().
  [[nodiscard]] constexpr std::uint32_t* line(std::uint32_t row) noexcept {
    return base_ + std::size_t{row} * stride_;
  }
  [[nodiscard]] constexpr const std::uint32_t* line(std::uint32_t row) const noexcept {
    return base_ + std::size_t{row} * stride_;
  }
  // The pixel at (px, py), which must be inside the bounds.
  [[nodiscard]] constexpr color at(std::int32_t px, std::int32_t py) const noexcept {
    return line(static_cast<std::uint32_t>(py))[px];
  }

private:
  std::uint32_t* base_ = nullptr;
  std::uint32_t width_ = 0, height_ = 0, stride_ = 0;
  rect clip_{}; // inside the bounds; changed by set_clip and reset_clip
};

// Sets every pixel of `area` (clipped) to `ink`.
constexpr void fill(surface& on, const rect& area, color ink) noexcept {
  const rect r = area.intersect(on.clip());
  for (std::int32_t y = r.top; y < r.bottom(); ++y)
    std::fill_n(on.line(static_cast<std::uint32_t>(y)) + r.left, r.width, ink);
}

// Lays `ink` over every pixel of `area` (clipped) at `alpha` (0 to 255), in linear light.
constexpr void blend(surface& on, const rect& area, color ink, unsigned alpha) noexcept {
  const rect r = area.intersect(on.clip());
  if (alpha >= 255) {
    fill(on, r, ink);
    return;
  }
  for (std::int32_t y = r.top; y < r.bottom(); ++y) {
    std::uint32_t* p = on.line(static_cast<std::uint32_t>(y)) + r.left;
    for (std::int32_t x = 0; x < r.width; ++x)
      p[x] = mix_light(p[x], ink, alpha);
  }
}

// Lays `ink` over the one pixel (px, py) at `coverage` (0 to 255) when it is inside the
// clip.
constexpr void cover(surface& on, std::int32_t px, std::int32_t py, color ink,
                     unsigned coverage) noexcept {
  const rect& k = on.clip();
  if (coverage == 0 || px < k.left || py < k.top || px >= k.right() || py >= k.bottom())
    return;
  std::uint32_t& p = on.line(static_cast<std::uint32_t>(py))[px];
  p = mix_light(p, ink, coverage);
}

} // namespace vtr::canvas
