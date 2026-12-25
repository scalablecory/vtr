// Shapes on a surface (surface.hpp), anti-aliased: a rounded rectangle, a ring and an arc of
// a given thickness with round ends, and strokes through points with round ends and joins
// (a check and a cross are two of them). An edge's pixel is covered by the share of it the
// shape takes, measured from the pixel's centre as the distance to the shape's outline, one
// pixel wide; that coverage lays the colour over what the pixel holds in linear light
// (light.hpp). Pixels wholly inside are set without a blend, pixels outside are not read.
// Coordinates are pixels, a pixel's centre at its index plus one half: a ring at (7, 7) of a
// 14-pixel box is centred in it. Everything is clipped to the surface's clip. Header only,
// no allocation.
#pragma once

#include <algorithm>
#include <cstdint>
#include <span>
#include <vtr/canvas/surface.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/fmath/sqrt.hpp>

namespace vtr::canvas {

// A point in pixels (not only whole ones): `px` across from the left, `py` down from the
// top.
struct point {
  float px = 0, py = 0;
};

namespace detail {
// The coverage, 0 to 255, of a pixel whose centre is `distance` from an outline (negative
// inside): all at half a pixel inside, none at half a pixel outside, straight between.
constexpr unsigned coverage_at(float distance) noexcept {
  const float c = 0.5f - distance;
  if (c <= 0)
    return 0;
  if (c >= 1)
    return 255;
  return static_cast<unsigned>(c * 255.0f + 0.5f);
}
inline float length(float x, float y) noexcept {
  return static_cast<float>(fmath::sqrt(static_cast<double>(x) * x + static_cast<double>(y) * y));
}
// A coordinate as a whole pixel, rounded down, kept well inside 32 bits.
inline std::int32_t whole(float v) noexcept {
  const float limit = static_cast<float>(surface::max_side) * 4;
  const float c = std::clamp(v, -limit, limit);
  const auto i = static_cast<std::int32_t>(c);
  return static_cast<float>(i) > c ? i - 1 : i;
}
// The whole pixels a shape reaching from (left, top) to (right, bottom) can touch, with a
// pixel's margin for its rim.
inline rect box_of(float left, float top, float right, float bottom) noexcept {
  const std::int32_t x0 = whole(left) - 1, y0 = whole(top) - 1;
  const std::int32_t x1 = whole(right) + 2, y1 = whole(bottom) + 2;
  return {x0, y0, x1 - x0, y1 - y0};
}
// Lays `ink` on the pixel at `coverage` times the shape's own opacity `alpha`.
inline void lay(surface& on, std::int32_t x, std::int32_t y, color ink, unsigned coverage,
                unsigned alpha) noexcept {
  cover(on, x, y, ink, alpha >= 255 ? coverage : (coverage * alpha + 127) / 255);
}
// The corner of a rounded rectangle: the `r` by `r` pixels from (x, y), against a quarter
// circle of radius `r` centred at (cx, cy).
inline void corner(surface& on, std::int32_t x, std::int32_t y, std::int32_t r, float cx, float cy,
                   color ink, unsigned alpha) noexcept {
  const rect part = rect{x, y, r, r}.intersect(on.clip());
  for (std::int32_t py = part.top; py < part.bottom(); ++py)
    for (std::int32_t px = part.left; px < part.right(); ++px) {
      const float d =
          length(static_cast<float>(px) + 0.5f - cx, static_cast<float>(py) + 0.5f - cy) -
          static_cast<float>(r);
      lay(on, px, py, ink, coverage_at(d), alpha);
    }
}
} // namespace detail

// Fills `area` with corners rounded to `radius` whole pixels (at most half the shorter
// side; 0: square), in `ink` at `alpha` (255: opaque). The straight edges lie on pixel
// edges, so only the corners are blended. A rectangle with an edge past +-2^30 draws
// nothing.
inline void fill_rounded(surface& on, const rect& area, std::int32_t radius, color ink,
                         unsigned alpha = 255) noexcept {
  constexpr std::int64_t limit = std::int64_t{1} << 30;
  const auto beyond = [](std::int64_t v) { return v < -limit || v > limit; };
  if (area.empty() || beyond(area.left) || beyond(area.top) ||
      beyond(std::int64_t{area.left} + area.width) ||
      beyond(std::int64_t{area.top} + area.height) || area.intersect(on.clip()).empty())
    return;
  const std::int32_t r = std::clamp<std::int32_t>(radius, 0, std::min(area.width, area.height) / 2);
  const auto paint = [&](const rect& part) {
    if (alpha >= 255)
      fill(on, part, ink);
    else
      blend(on, part, ink, alpha);
  };
  paint({area.left + r, area.top, area.width - 2 * r, area.height}); // the middle
  paint({area.left, area.top + r, r, area.height - 2 * r});          // the left band
  paint({area.right() - r, area.top + r, r, area.height - 2 * r});   // the right band
  if (r == 0)
    return;
  const auto rf = static_cast<float>(r);
  const auto left = static_cast<float>(area.left), top = static_cast<float>(area.top);
  const auto right = static_cast<float>(area.right()), bottom = static_cast<float>(area.bottom());
  detail::corner(on, area.left, area.top, r, left + rf, top + rf, ink, alpha);
  detail::corner(on, area.right() - r, area.top, r, right - rf, top + rf, ink, alpha);
  detail::corner(on, area.left, area.bottom() - r, r, left + rf, bottom - rf, ink, alpha);
  detail::corner(on, area.right() - r, area.bottom() - r, r, right - rf, bottom - rf, ink, alpha);
}

// A circular arc in `ink` centred at `centre`, `radius` to the middle of its stroke,
// `thickness` wide, with round ends: from `start` turns clockwise from twelve o'clock, for
// `sweep` turns (1 or more: the whole ring, without ends; 0 or less, or no thickness:
// nothing).
inline void arc(surface& on, point centre, float radius, float thickness, float start, float sweep,
                color ink) noexcept {
  if (thickness <= 0 || radius < 0 || sweep <= 0)
    return;
  const float half = thickness / 2;
  const float reach = radius + half;
  const rect box =
      detail::box_of(centre.px - reach, centre.py - reach, centre.px + reach, centre.py + reach)
          .intersect(on.clip());
  const bool whole = sweep >= 1;
  constexpr double turn = 2 * 3.14159265358979323846;
  // The ends' directions on the screen (y down): clockwise from up is (sin, -cos).
  const point from{static_cast<float>(fmath::sin(turn * start)),
                   static_cast<float>(-fmath::cos(turn * start))};
  const point to{static_cast<float>(fmath::sin(turn * (start + sweep))),
                 static_cast<float>(-fmath::cos(turn * (start + sweep)))};
  // > 0 when v is clockwise of u (y down).
  const auto cross = [](point u, point v) { return u.px * v.py - u.py * v.px; };
  for (std::int32_t py = box.top; py < box.bottom(); ++py)
    for (std::int32_t px = box.left; px < box.right(); ++px) {
      const point p{static_cast<float>(px) + 0.5f - centre.px,
                    static_cast<float>(py) + 0.5f - centre.py};
      bool inside = whole;
      if (!whole)
        inside = sweep <= 0.5f ? cross(from, p) >= 0 && cross(p, to) >= 0
                               : !(cross(to, p) > 0 && cross(p, from) > 0);
      float d;
      if (inside) {
        const float off = detail::length(p.px, p.py) - radius;
        d = (off < 0 ? -off : off) - half;
      } else { // the nearer end's round cap
        const float a = detail::length(p.px - from.px * radius, p.py - from.py * radius);
        const float b = detail::length(p.px - to.px * radius, p.py - to.py * radius);
        d = std::min(a, b) - half;
      }
      cover(on, px, py, ink, detail::coverage_at(d));
    }
}

// A whole ring: an arc with no ends.
inline void ring(surface& on, point centre, float radius, float thickness, color ink) noexcept {
  arc(on, centre, radius, thickness, 0, 1, ink);
}

// A stroke in `ink`, `thickness` wide, through `points` in order, with round ends and
// joins; each pixel blended once, by its distance to the nearest segment.
inline void stroke(surface& on, std::span<const point> points, float thickness,
                   color ink) noexcept {
  if (points.empty() || thickness <= 0)
    return;
  const float half = thickness / 2;
  float left = points[0].px, right = left, top = points[0].py, bottom = top;
  for (const point& p : points) {
    left = std::min(left, p.px);
    right = std::max(right, p.px);
    top = std::min(top, p.py);
    bottom = std::max(bottom, p.py);
  }
  const rect box =
      detail::box_of(left - half, top - half, right + half, bottom + half).intersect(on.clip());
  for (std::int32_t py = box.top; py < box.bottom(); ++py)
    for (std::int32_t px = box.left; px < box.right(); ++px) {
      const point p{static_cast<float>(px) + 0.5f, static_cast<float>(py) + 0.5f};
      float nearest = detail::length(p.px - points[0].px, p.py - points[0].py);
      for (std::size_t i = 1; i < points.size(); ++i) {
        const point a = points[i - 1], b = points[i];
        const float vx = b.px - a.px, vy = b.py - a.py, wx = p.px - a.px, wy = p.py - a.py;
        const float along = vx * vx + vy * vy;
        const float t = along > 0 ? std::clamp((wx * vx + wy * vy) / along, 0.0f, 1.0f) : 0.0f;
        nearest = std::min(nearest, detail::length(wx - t * vx, wy - t * vy));
      }
      cover(on, px, py, ink, detail::coverage_at(nearest - half));
    }
}

// A check mark in `ink` in `box` (a square works best), its stroke `thickness` wide.
inline void check(surface& on, const rect& box, float thickness, color ink) noexcept {
  const auto x = static_cast<float>(box.left), y = static_cast<float>(box.top);
  const auto w = static_cast<float>(box.width), h = static_cast<float>(box.height);
  const point marks[] = {{x + w * 0.21f, y + h * 0.53f},
                         {x + w * 0.41f, y + h * 0.71f},
                         {x + w * 0.79f, y + h * 0.30f}};
  stroke(on, marks, thickness, ink);
}

// A cross (an x) in `ink` in `box`, its strokes `thickness` wide.
inline void cross(surface& on, const rect& box, float thickness, color ink) noexcept {
  const auto x = static_cast<float>(box.left), y = static_cast<float>(box.top);
  const auto w = static_cast<float>(box.width), h = static_cast<float>(box.height);
  const point down[] = {{x + w * 0.29f, y + h * 0.29f}, {x + w * 0.71f, y + h * 0.71f}};
  const point up[] = {{x + w * 0.71f, y + h * 0.29f}, {x + w * 0.29f, y + h * 0.71f}};
  stroke(on, down, thickness, ink);
  stroke(on, up, thickness, ink);
}

} // namespace vtr::canvas
