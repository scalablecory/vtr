// The canvas's shapes (shapes.hpp) against expected pixels: a rounded corner's coverage
// pixel by pixel, a ring's rim on its axis (inside, on the outline, outside), an arc's
// sector and its round end, the check and cross inside their box, alpha, and every shape
// clipped at every edge of a framed surface.
#include <cstdint>
#include <vtr/canvas/shapes.hpp>
#include <vtr/testing/testing.hpp>

#include "canvas_frame.hpp"

using namespace vtr::canvas;
using vtr::canvas::testing::frame;

namespace {
constexpr color white = 0xffffff, black = 0x000000;
// White laid over black at `coverage`.
std::uint32_t at_coverage(unsigned coverage) { return mix_light(black, white, coverage); }
} // namespace

TEST_CASE("canvas rounded: a corner's pixels are covered by the share the quarter circle "
          "takes; the straight edges are whole") {
  frame f(16, 16);
  fill(f.canvas, f.canvas.bounds(), black);
  fill_rounded(f.canvas, {0, 0, 16, 16}, 4, white);
  // Centre (4, 4), radius 4: pixel (0, 0)'s centre is 4.95 away (none), (1, 0)'s 4.30 (a
  // fifth: 0.5 - 0.30), (1, 1)'s and (3, 0)'s 3.54 (0.96 of it).
  CHECK_EQ(f.canvas.at(0, 0), black);
  CHECK_EQ(f.canvas.at(1, 0), at_coverage(51));
  CHECK_EQ(f.canvas.at(0, 1), at_coverage(51));
  CHECK_EQ(f.canvas.at(1, 1), at_coverage(246));
  CHECK_EQ(f.canvas.at(3, 0), at_coverage(246));
  CHECK_EQ(f.canvas.at(4, 0), white);  // the middle column
  CHECK_EQ(f.canvas.at(0, 4), white);  // the left band
  CHECK_EQ(f.canvas.at(15, 4), white); // the right band
  CHECK_EQ(f.canvas.at(8, 8), white);
  // The four corners alike.
  CHECK_EQ(f.canvas.at(15, 15), black);
  CHECK_EQ(f.canvas.at(14, 15), at_coverage(51));
  CHECK_EQ(f.canvas.at(15, 0), black);
  CHECK_EQ(f.canvas.at(0, 15), black);
  CHECK_EQ(f.canvas.at(14, 14), at_coverage(246));
  CHECK_EQ(f.canvas.at(1, 14), at_coverage(246));
  CHECK_EQ(f.canvas.at(14, 1), at_coverage(246));
}

TEST_CASE("canvas rounded: a radius past half the shorter side is half of it; 0 is square; "
          "alpha lays the colour at that opacity") {
  frame f(8, 4), g(8, 4);
  fill(f.canvas, f.canvas.bounds(), black);
  fill(g.canvas, g.canvas.bounds(), black);
  fill_rounded(f.canvas, {0, 0, 8, 4}, 100, white);
  fill_rounded(g.canvas, {0, 0, 8, 4}, 2, white);
  CHECK(f.pixels == g.pixels);
  frame h(8, 4);
  fill_rounded(h.canvas, {0, 0, 8, 4}, 0, white);
  CHECK_EQ(h.count(white), 32u);
  frame k(4, 4);
  fill(k.canvas, k.canvas.bounds(), black);
  fill_rounded(k.canvas, {0, 0, 4, 4}, 0, white, 128);
  CHECK_EQ(k.count(at_coverage(128)), 16u);
  // A corner pixel at half opacity: its coverage halved.
  frame m(16, 16);
  fill(m.canvas, m.canvas.bounds(), black);
  fill_rounded(m.canvas, {0, 0, 16, 16}, 4, white, 128);
  CHECK_EQ(m.canvas.at(1, 1), at_coverage((246 * 128 + 127) / 255));
  CHECK_EQ(m.canvas.at(8, 8), at_coverage(128));
}

TEST_CASE("canvas ring: on its axis, whole inside the stroke, half on the outline, none past "
          "it, and the same in every direction") {
  frame f(34, 34);
  fill(f.canvas, f.canvas.bounds(), black);
  // Centred on a pixel centre, so the axis pixels are whole distances from it.
  ring(f.canvas, {16.5f, 16.5f}, 8, 2, white);
  CHECK_EQ(f.canvas.at(16 + 8, 16), white);            // the stroke's middle
  CHECK_EQ(f.canvas.at(16 + 9, 16), at_coverage(128)); // the outer outline
  CHECK_EQ(f.canvas.at(16 + 7, 16), at_coverage(128)); // the inner outline
  CHECK_EQ(f.canvas.at(16 + 10, 16), black);
  CHECK_EQ(f.canvas.at(16 + 6, 16), black);
  CHECK_EQ(f.canvas.at(16, 16), black); // the hole
  for (const auto& [dx, dy] : {std::pair{-9, 0}, std::pair{0, 9}, std::pair{0, -9}})
    CHECK_EQ(f.canvas.at(16 + dx, 16 + dy), at_coverage(128));
  for (const auto& [dx, dy] : {std::pair{-8, 0}, std::pair{0, 8}, std::pair{0, -8}})
    CHECK_EQ(f.canvas.at(16 + dx, 16 + dy), white);
  // A diagonal pixel at (6, 6): 8.49 from the centre, inside the stroke.
  CHECK_EQ(f.canvas.at(16 + 6, 16 + 6), white);
  CHECK(f.border_untouched());
}

TEST_CASE("canvas arc: a quarter from twelve o'clock covers its sector, ends round, and "
          "leaves the rest of the circle") {
  frame f(34, 34);
  fill(f.canvas, f.canvas.bounds(), black);
  arc(f.canvas, {16.5f, 16.5f}, 8, 2, 0, 0.25f, white);
  CHECK_EQ(f.canvas.at(16, 16 - 8), white);     // twelve o'clock: its start
  CHECK_EQ(f.canvas.at(16 + 8, 16), white);     // three o'clock: its end
  CHECK_EQ(f.canvas.at(16 + 6, 16 - 6), white); // between
  CHECK_EQ(f.canvas.at(16 - 8, 16), black);     // nine o'clock
  CHECK_EQ(f.canvas.at(16, 16 + 8), black);     // six o'clock
  CHECK_EQ(f.canvas.at(16 - 6, 16 + 6), black);
  // The round ends: one pixel before the start and after the end, on the stroke's middle,
  // are a radius from the end's centre: half covered.
  CHECK_EQ(f.canvas.at(16 - 1, 16 - 8), at_coverage(128));
  CHECK_EQ(f.canvas.at(16 + 8, 16 + 1), at_coverage(128));
  CHECK_EQ(f.canvas.at(16 - 2, 16 - 8), black);
}

TEST_CASE("canvas arc: three quarters cover all but the last quarter; a sweep of 0 draws "
          "nothing and of 1 the ring") {
  frame f(34, 34);
  fill(f.canvas, f.canvas.bounds(), black);
  arc(f.canvas, {16.5f, 16.5f}, 8, 2, 0, 0.75f, white);
  CHECK_EQ(f.canvas.at(16 + 8, 16), white);
  CHECK_EQ(f.canvas.at(16, 16 + 8), white);
  CHECK_EQ(f.canvas.at(16 - 8, 16), white);     // its end at nine o'clock
  CHECK_EQ(f.canvas.at(16 - 6, 16 - 6), black); // the quarter left
  frame none(34, 34);
  arc(none.canvas, {16.5f, 16.5f}, 8, 2, 0.3f, 0, white);
  arc(none.canvas, {16.5f, 16.5f}, 8, 0, 0, 1, white);
  CHECK_EQ(none.count(frame::ground), 34u * 34u);
  frame a(34, 34), b(34, 34);
  arc(a.canvas, {16.5f, 16.5f}, 8, 2, 0.4f, 1.5f, white);
  ring(b.canvas, {16.5f, 16.5f}, 8, 2, white);
  CHECK(a.pixels == b.pixels);
}

TEST_CASE("canvas check and cross: strokes inside their box, through its middle") {
  frame f(20, 20);
  fill(f.canvas, f.canvas.bounds(), black);
  check(f.canvas, {2, 2, 16, 16}, 2, white);
  // The check's corner at (0.41, 0.71) of the box: (8.56, 13.36).
  CHECK_EQ(f.canvas.at(8, 13), white);
  for (std::int32_t y = 0; y < 20; ++y)
    for (std::int32_t x = 0; x < 20; ++x)
      if (x < 2 || y < 2 || x >= 18 || y >= 18)
        CHECK_EQ(f.canvas.at(x, y), black);
  CHECK_EQ(f.canvas.at(4, 15), black); // below the short stroke
  frame g(20, 20);
  fill(g.canvas, g.canvas.bounds(), black);
  cross(g.canvas, {2, 2, 16, 16}, 2, white);
  CHECK_EQ(g.canvas.at(9, 9), white);  // where the strokes cross
  CHECK_EQ(g.canvas.at(6, 6), white);  // the down stroke
  CHECK_EQ(g.canvas.at(13, 6), white); // the up stroke
  CHECK_EQ(g.canvas.at(9, 4), black);  // between the arms
  CHECK_EQ(g.canvas.at(4, 9), black);
}

TEST_CASE("canvas shapes: each shape past every edge, and far outside, writes only inside "
          "the surface") {
  for (const auto& at : {point{0, 0}, point{12, 0}, point{0, 9}, point{12, 9}, point{6, -3},
                         point{-3, 4}, point{15, 4}, point{6, 12}}) {
    frame f(12, 9);
    ring(f.canvas, at, 4, 3, white);
    arc(f.canvas, at, 5, 2, 0.1f, 0.6f, white);
    const point line[] = {{at.px - 8, at.py - 8}, at, {at.px + 8, at.py - 2}};
    stroke(f.canvas, line, 3, white);
    const rect box{static_cast<std::int32_t>(at.px) - 5, static_cast<std::int32_t>(at.py) - 5, 10,
                   10};
    fill_rounded(f.canvas, box, 3, white);
    check(f.canvas, box, 2, white);
    cross(f.canvas, box, 2, white);
    CHECK(f.border_untouched());
    CHECK(f.count(white) > 0);
  }
  frame g(12, 9);
  ring(g.canvas, {1e9f, -1e9f}, 4, 3, white);
  ring(g.canvas, {6, 4}, 1e9f, 3, white);
  arc(g.canvas, {-1e30f, 0}, 1e30f, 2, 0, 0.5f, white);
  fill_rounded(g.canvas, {-2000000000, -2000000000, 2100000000, 2100000000}, 1000000000, white);
  fill_rounded(g.canvas, {1, 1, 4, 4}, -3, white);
  const point far[] = {{-1e9f, -1e9f}, {1e9f, 1e9f}};
  stroke(g.canvas, far, 1, white);
  CHECK(g.border_untouched());
}

TEST_CASE("canvas shapes: the clip limits every shape to it") {
  frame f(20, 20);
  f.canvas.set_clip({5, 5, 6, 6});
  ring(f.canvas, {10, 10}, 6, 4, white);
  fill_rounded(f.canvas, {0, 0, 20, 20}, 5, white);
  check(f.canvas, {0, 0, 20, 20}, 3, white);
  for (std::int32_t y = 0; y < 20; ++y)
    for (std::int32_t x = 0; x < 20; ++x)
      if (x < 5 || y < 5 || x >= 11 || y >= 11)
        CHECK_EQ(f.canvas.at(x, y), frame::ground);
  CHECK_EQ(f.canvas.at(7, 7), white);
}
