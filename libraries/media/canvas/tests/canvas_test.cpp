// The canvas's light, surface, fills, text and present (light.hpp, surface.hpp, text.hpp,
// present.hpp): linear light against the sRGB formula, blending at 0, 1 and between,
// clipping at every edge of a surface framed by pixels that must stay untouched, and the
// copy to framebuffers of several formats.
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>
#include <vtr/canvas/present.hpp>
#include <vtr/canvas/text.hpp>
#include <vtr/testing/testing.hpp>

#include "canvas_frame.hpp"

using namespace vtr::canvas;
using vtr::canvas::testing::frame;

TEST_CASE("canvas light: every sRGB code goes to linear light and back unchanged") {
  for (unsigned c = 0; c < 256; ++c)
    CHECK_EQ(unsigned{srgb_code(linear_of[c])}, c);
  CHECK_EQ(linear_of[0], 0u);
  CHECK_EQ(linear_of[255], 65535u);
  // IEC 61966-2-1's two pieces: 10 is on the straight part, 128 on the curve
  // (((128/255 + 0.055) / 1.055)^2.4 = 0.21586).
  CHECK_EQ(linear_of[10], static_cast<std::uint16_t>(10 / 255.0 / 12.92 * 65535 + 0.5));
  CHECK_EQ(linear_of[128], 14146u);
}

TEST_CASE("canvas light: every linear value goes to the code whose linear value is nearest, "
          "a tie to the lower") {
  // The nearest code of each value 0 to 65535, by distance alone.
  unsigned near = 0, wrong = 0, first_wrong = 0;
  for (unsigned linear = 0; linear < 65536; ++linear) {
    while (near < 255 && linear_of[near + 1] - static_cast<int>(linear) <
                             static_cast<int>(linear) - linear_of[near])
      ++near;
    if (srgb_code(linear) != near && wrong++ == 0)
      first_wrong = linear;
  }
  CHECK_EQ(wrong, 0u);
  CHECK_EQ(first_wrong, 0u);
  // The table is a quarter of the bytes of one indexed by 12 bits.
  CHECK(sizeof(srgb_of) <= 1024);
}

TEST_CASE("canvas light: a mix is the under colour at 0, the over colour at 255, and "
          "half the light between") {
  CHECK_EQ(mix_light(0x123456, 0xabcdef, 0), 0x123456u);
  CHECK_EQ(mix_light(0x123456, 0xabcdef, 255), 0xabcdefu);
  // Half of white's light over black: sRGB 188 (1.055 * 0.502^(1/2.4) - 0.055 = 0.7367),
  // not the codes' midpoint 128.
  CHECK_EQ(mix_light(0x000000, 0xffffff, 128), 0xbcbcbcu);
  CHECK_EQ(mix_light(0xffffff, 0x000000, 128), 0xbbbbbbu);
  // Channels are mixed apart: red over blue.
  CHECK_EQ(mix_light(0x0000ff, 0xff0000, 128), 0xbc00bbu);
  // A step of coverage from either end moves the mix where the code can show it (1/255 of
  // white is code 13; 254/255 of it rounds to 255, as the formula's 254.8 does).
  CHECK_EQ(mix_light(0x000000, 0xffffff, 1), 0x0d0d0du);
  CHECK_EQ(mix_light(0xffffff, 0x000000, 254), 0x0d0d0du);
  CHECK_EQ(mix_light(0x000000, 0xffffff, 254), 0xffffffu);
}

TEST_CASE("canvas surface: memory too small, a zero side or one past the largest gives an "
          "empty surface that draws nothing") {
  std::vector<std::uint32_t> pixels(100, 7);
  CHECK_EQ(surface(pixels, 10, 10, 10).width(), 10u);
  CHECK_EQ(surface(std::span(pixels).first(99), 10, 10, 10).width(), 0u);
  CHECK_EQ(surface(pixels, 0, 10, 10).width(), 0u);
  CHECK_EQ(surface(pixels, 10, 0, 10).width(), 0u);
  CHECK_EQ(surface(pixels, surface::max_side + 1, 1, surface::max_side + 1).width(), 0u);
  // The last line needs only its width: 9 lines of stride 11 and one of 10 is 109.
  std::vector<std::uint32_t> more(109, 7);
  CHECK_EQ(surface(more, 10, 10, 11).height(), 10u);
  CHECK_EQ(surface(std::span(more).first(108), 10, 10, 11).height(), 0u);
  surface none{std::span(pixels).first(99), 10, 10, 10};
  fill(none, {0, 0, 10, 10}, 1);
  blend(none, {0, 0, 10, 10}, 1, 128);
  cover(none, 0, 0, 1, 255);
  for (const std::uint32_t p : pixels)
    CHECK_EQ(p, 7u);
}

TEST_CASE("canvas fill: a rectangle past every edge fills to the edges and no further") {
  frame f(12, 9);
  fill(f.canvas, {-5, -5, 100, 100}, 0x112233);
  CHECK(f.border_untouched());
  CHECK_EQ(f.count(0x112233), 12u * 9u);
  frame g(12, 9);
  fill(g.canvas, {10, 7, 5, 5}, 0x445566); // right and bottom
  CHECK(g.border_untouched());
  CHECK_EQ(g.count(0x445566), 4u);
  CHECK_EQ(g.canvas.at(11, 8), 0x445566u);
  CHECK_EQ(g.canvas.at(9, 8), frame::ground);
  frame h(12, 9);
  fill(h.canvas, {-3, -4, 4, 5}, 0x778899); // left and top
  CHECK(h.border_untouched());
  CHECK_EQ(h.count(0x778899), 1u);
  CHECK_EQ(h.canvas.at(0, 0), 0x778899u);
}

TEST_CASE("canvas fill: rectangles at the integer limits, empty or wholly outside, draw "
          "nothing out of bounds") {
  frame f(8, 8);
  constexpr std::int32_t big = std::numeric_limits<std::int32_t>::max();
  constexpr std::int32_t small = std::numeric_limits<std::int32_t>::min();
  fill(f.canvas, {big - 1, 0, big, 4}, 1);
  fill(f.canvas, {small, small, big, big}, 2);
  fill(f.canvas, {0, 0, 0, 8}, 3);
  fill(f.canvas, {0, 0, 8, -1}, 4);
  fill(f.canvas, {8, 0, 1, 8}, 5);
  CHECK(f.border_untouched());
  CHECK_EQ(f.count(frame::ground), 64u);
  fill(f.canvas, {small, 2, big, 1}, 6); // ends before x = 0, so nothing
  CHECK_EQ(f.count(frame::ground), 64u);
  fill(f.canvas, {small + 2, 2, big, 1}, 7); // ends at x = 1: one pixel
  CHECK_EQ(f.count(7), 1u);
  CHECK(f.border_untouched());
}

TEST_CASE("canvas fill: the clip limits every fill, and reset_clip lifts it") {
  frame f(10, 10);
  f.canvas.set_clip({2, 3, 4, 5});
  fill(f.canvas, f.canvas.bounds(), 0xaa);
  CHECK_EQ(f.count(0xaa), 20u);
  CHECK_EQ(f.canvas.at(2, 3), 0xaau);
  CHECK_EQ(f.canvas.at(5, 7), 0xaau);
  CHECK_EQ(f.canvas.at(1, 3), frame::ground);
  CHECK_EQ(f.canvas.at(6, 7), frame::ground);
  CHECK_EQ(f.canvas.at(2, 8), frame::ground);
  f.canvas.set_clip({-5, -5, 100, 100});
  CHECK(f.canvas.clip() == f.canvas.bounds());
  f.canvas.reset_clip();
  CHECK(f.canvas.clip() == f.canvas.bounds());
  fill(f.canvas, f.canvas.bounds(), 0xbb);
  CHECK_EQ(f.count(0xbb), 100u);
  CHECK(f.border_untouched());
}

TEST_CASE("canvas blend: over a rectangle, at 0 nothing, at 255 the colour, between the "
          "mix in linear light") {
  frame f(4, 1);
  fill(f.canvas, f.canvas.bounds(), 0x000000);
  blend(f.canvas, {0, 0, 1, 1}, 0xffffff, 0);
  blend(f.canvas, {1, 0, 1, 1}, 0xffffff, 255);
  blend(f.canvas, {2, 0, 2, 1}, 0xffffff, 128);
  CHECK_EQ(f.canvas.at(0, 0), 0x000000u);
  CHECK_EQ(f.canvas.at(1, 0), 0xffffffu);
  CHECK_EQ(f.canvas.at(2, 0), 0xbcbcbcu);
  CHECK_EQ(f.canvas.at(3, 0), 0xbcbcbcu);
  cover(f.canvas, -1, 0, 0x123456, 255);
  cover(f.canvas, 4, 0, 0x123456, 255);
  cover(f.canvas, 0, 1, 0x123456, 255);
  cover(f.canvas, 0, -1, 0x123456, 255);
  CHECK(f.border_untouched());
}

TEST_CASE("canvas rect: intersect, unite and grown") {
  const rect a{0, 0, 10, 10}, b{5, 6, 10, 10};
  CHECK(a.intersect(b) == (rect{5, 6, 5, 4}));
  CHECK(a.intersect({20, 20, 1, 1}).empty());
  CHECK(a.intersect({0, 0, 0, 5}).empty());
  CHECK(a.unite(b) == (rect{0, 0, 15, 16}));
  CHECK(a.unite({}) == a);
  CHECK(rect{}.unite(b) == b);
  CHECK(a.grown(2) == (rect{-2, -2, 14, 14}));
}

TEST_CASE("canvas text: glyphs in one colour on what is there, the font's pixels at each "
          "scale") {
  frame f(40, 40);
  const std::int32_t end = draw_text(f.canvas, 1, 2, "Hi", 0xffffff);
  CHECK_EQ(end, 1 + 2 * glyph_width);
  // Each pixel is the font's: set pixels white, the rest untouched.
  const auto& h = vtr::text_grid::font_8x16::glyphs[vtr::text_grid::glyph_index(U'H')];
  for (std::int32_t gy = 0; gy < glyph_height; ++gy)
    for (std::int32_t gx = 0; gx < glyph_width; ++gx) {
      const bool set = (h[static_cast<std::size_t>(gy)] & (0x80u >> gx)) != 0;
      CHECK_EQ(f.canvas.at(1 + gx, 2 + gy), set ? 0xffffffu : frame::ground);
    }
  frame g(40, 40);
  draw_text(g.canvas, 0, 0, "H", 0xffffff, 2);
  for (std::int32_t y = 0; y < 2 * glyph_height; ++y)
    for (std::int32_t x = 0; x < 2 * glyph_width; ++x)
      CHECK_EQ(g.canvas.at(x, y), f.canvas.at(1 + x / 2, 2 + y / 2));
  CHECK(f.border_untouched());
  CHECK(g.border_untouched());
}

TEST_CASE("canvas text: a code point the font lacks and an ill-formed byte draw U+FFFD, and "
          "each counts as one glyph") {
  CHECK_EQ(glyph_count("a\xffz"), 3);
  CHECK_EQ(glyph_count("\xe2\x80\xa6"), 1);
  CHECK_EQ(text_width("\xc2\xb5s", 2), 2 * 2 * glyph_width);
  frame a(8, 16), b(8, 16);
  draw_text(a.canvas, 0, 0, "\xff", 0xffffff);
  draw_text(b.canvas, 0, 0, "\xef\xbf\xbd", 0xffffff);
  CHECK(a.pixels == b.pixels);
  CHECK(a.count(0xffffff) > 0);
}

TEST_CASE("canvas text: text wider than its width ends in an ellipsis inside it") {
  frame f(80, 16), g(80, 16);
  const std::int32_t end = draw_text(f.canvas, 0, 0, "abcdefgh", 0xffffff, 1, 4 * glyph_width + 3);
  CHECK_EQ(end, 4 * glyph_width);
  draw_text(g.canvas, 0, 0, "abc\xe2\x80\xa6", 0xffffff);
  CHECK(f.pixels == g.pixels);
  // Text that fits is drawn whole, and a width under one glyph draws nothing.
  CHECK_EQ(draw_text(f.canvas, 0, 0, "ab", 0xffffff, 1, 2 * glyph_width), 2 * glyph_width);
  frame h(80, 16);
  CHECK_EQ(draw_text(h.canvas, 5, 0, "ab", 0xffffff, 1, glyph_width - 1), 5);
  CHECK_EQ(h.count(frame::ground), 80u * 16u);
}

TEST_CASE("canvas text: glyphs past every edge are cut at the clip") {
  frame f(20, 20);
  draw_text(f.canvas, -4, -8, "WWWW", 0xffffff, 1);
  draw_text(f.canvas, 14, 12, "WWWW", 0xffffff, 1);
  CHECK(f.border_untouched());
  CHECK(f.count(0xffffff) > 0);
  // Under a clip, the pixels drawn are exactly the unclipped drawing's inside it.
  frame g(20, 20), whole(20, 20);
  g.canvas.set_clip({4, 6, 5, 7});
  draw_text(g.canvas, 0, 0, "WM", 0xffffff, 1);
  draw_text(whole.canvas, 0, 0, "WM", 0xffffff, 1);
  for (std::int32_t y = 0; y < 20; ++y)
    for (std::int32_t x = 0; x < 20; ++x) {
      const bool inside = x >= 4 && x < 9 && y >= 6 && y < 13;
      CHECK_EQ(g.canvas.at(x, y), inside ? whole.canvas.at(x, y) : frame::ground);
    }
  CHECK(g.count(0xffffff) > 0);
}

namespace {
// A framebuffer of `w` by `h` pixels of `format`, with one spare pixel's bytes after each
// line (stride w + 1) and a guard line after, all 0xee.
struct target {
  std::vector<std::byte> bytes;
  vtr::text_grid::framebuffer_view view;
  target(std::uint32_t w, std::uint32_t h, vtr::text_grid::pixel_format format)
      : bytes(std::size_t{w + 1} * (h + 1) * format.bytes, std::byte{0xee}),
        view{bytes.data(), w, h, w + 1, format} {}
  [[nodiscard]] std::uint32_t at(std::uint32_t x, std::uint32_t y) const {
    std::uint32_t v = 0;
    for (unsigned i = 0; i < view.format.bytes; ++i)
      v |= std::uint32_t{static_cast<std::uint8_t>(
               bytes[(std::size_t{y} * view.stride + x) * view.format.bytes + i])}
           << (8 * i);
    return v;
  }
};
} // namespace

TEST_CASE("canvas present: bgrx_8888 takes the pixels as they are, rgbx_8888 swaps red and "
          "blue, and a 16-bit format encodes each") {
  frame f(4, 3);
  fill(f.canvas, f.canvas.bounds(), 0x102030);
  fill(f.canvas, {1, 1, 2, 1}, 0xff8000);
  target q(4, 3, vtr::text_grid::bgrx_8888);
  CHECK_EQ(present(f.canvas, f.canvas.bounds(), q.view), 12u);
  CHECK_EQ(q.at(0, 0), 0x102030u);
  CHECK_EQ(q.at(1, 1), 0xff8000u);
  CHECK_EQ(q.at(4, 0), 0xeeeeeeeeu); // the stride's spare pixel
  target r(4, 3, vtr::text_grid::rgbx_8888);
  present(f.canvas, f.canvas.bounds(), r.view);
  CHECK_EQ(r.at(0, 0), 0x302010u);
  CHECK_EQ(r.at(2, 1), 0x0080ffu);
  constexpr vtr::text_grid::pixel_format rgb565{0xf800u, 0x07e0u, 0x001fu, 2};
  target s(4, 3, rgb565);
  present(f.canvas, f.canvas.bounds(), s.view);
  CHECK_EQ(s.at(1, 1), rgb565.encode({0xff, 0x80, 0x00}));
  CHECK_EQ(s.at(3, 2), rgb565.encode({0x10, 0x20, 0x30}));
  CHECK_EQ(s.at(4, 2), 0xeeeeu);
}

TEST_CASE("canvas present: only the area is written, clipped to both sizes; an invalid "
          "view is left alone") {
  frame f(6, 6);
  fill(f.canvas, f.canvas.bounds(), 0x010203);
  target q(4, 4, vtr::text_grid::bgrx_8888); // smaller than the surface
  CHECK_EQ(present(f.canvas, {2, 1, 10, 2}, q.view), 4u);
  CHECK_EQ(q.at(2, 1), 0x010203u);
  CHECK_EQ(q.at(3, 2), 0x010203u);
  CHECK_EQ(q.at(1, 1), 0xeeeeeeeeu);
  CHECK_EQ(q.at(2, 3), 0xeeeeeeeeu);
  CHECK_EQ(q.at(4, 1), 0xeeeeeeeeu);
  CHECK_EQ(present(f.canvas, {-3, -3, 2, 2}, q.view), 0u);
  target bad(4, 4, {0, 0, 0, 4});
  CHECK_EQ(present(f.canvas, f.canvas.bounds(), bad.view), 0u);
  CHECK_EQ(bad.at(0, 0), 0xeeeeeeeeu);
}
