// The text grid's pixels: formats and the palette, and painted framebuffers compared with
// images rendered here from the expected text (a reference renderer apart from paint.cpp:
// it reads the font's bitmaps per pixel and writes each pixel's bytes by hand).
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/text_grid/grid.hpp>

using namespace vtr::text_grid;

namespace {
// GOP-style formats beyond the two 8-8-8-8 orders.
constexpr pixel_format rgb565{0xf800u, 0x07e0u, 0x001fu, 2};
constexpr pixel_format rgb555{0x7c00u, 0x03e0u, 0x001fu, 2};
constexpr pixel_format rgb444{0x0f00u, 0x00f0u, 0x000fu, 2};
constexpr pixel_format rgb_packed{0x0000ffu, 0x00ff00u, 0xff0000u, 3}; // red first, 3 bytes
constexpr pixel_format rgb332{0xe0u, 0x1cu, 0x03u, 1};

// One expected row: its text and the colours of every cell.
struct row_spec {
  std::u32string text;
  attribute attr{};
};

// The glyph rows of `cp`, found by a linear search of the font (U+FFFD when absent).
const std::array<std::uint8_t, font_8x16::height>& bitmap(char32_t cp) {
  for (std::size_t i = 0; i < font_8x16::glyph_count; ++i)
    if (font_8x16::code_points[i] == cp)
      return font_8x16::glyphs[i];
  return font_8x16::glyphs[font_8x16::replacement];
}

// A framebuffer of `w` by `h` pixels, `stride` apart, filled with `fill` bytes.
struct frame {
  std::uint32_t w, h, stride;
  pixel_format format;
  std::vector<std::byte> bytes;
  frame(std::uint32_t width, std::uint32_t height, std::uint32_t pitch, pixel_format f,
        std::byte fill = std::byte{0xa5})
      : w(width), h(height), stride(pitch), format(f),
        bytes(std::size_t{pitch} * height * f.bytes, fill) {}
  [[nodiscard]] framebuffer_view view() { return {bytes.data(), w, h, stride, format}; }
  void set(std::uint32_t x, std::uint32_t y, std::uint32_t v) {
    for (unsigned i = 0; i < format.bytes; ++i)
      bytes[(std::size_t{y} * stride + x) * format.bytes + i] = std::byte(v >> (8 * i));
  }
};

// What a grid over `f`'s size draws for `rows` (row 0 the status line): every pixel of
// the view the background, then each cell's glyph at the layout's scale. The pixel value
// of each palette entry is `values` (computed by hand by the caller, not by encode).
frame expected(frame f, const std::vector<row_spec>& rows, const std::uint32_t (&values)[16]) {
  const grid_layout g = layout_for(f.view());
  for (std::uint32_t y = 0; y < f.h; ++y)
    for (std::uint32_t x = 0; x < f.w; ++x)
      f.set(x, y, values[0]);
  for (std::uint32_t r = 0; r < g.rows; ++r) {
    const row_spec spec = r < rows.size() ? rows[r] : row_spec{};
    for (std::uint32_t c = 0; c < g.columns; ++c) {
      const char32_t cp = c < spec.text.size() ? spec.text[c] : U' ';
      const auto& bits = bitmap(cp);
      for (std::uint32_t py = 0; py < 16 * g.scale; ++py)
        for (std::uint32_t px = 0; px < 8 * g.scale; ++px) {
          const bool ink = (bits[py / g.scale] >> (7 - px / g.scale)) & 1;
          const color k = ink ? spec.attr.foreground : spec.attr.background;
          f.set(c * 8 * g.scale + px, r * 16 * g.scale + py, values[static_cast<int>(k)]);
        }
    }
  }
  return f;
}

// The palette's pixel values in bgrx_8888 and rgbx_8888, written out from the table in
// pixel.hpp.
constexpr std::uint32_t bgrx_values[16] = {
    0x121212, 0xcc3333, 0x33aa44, 0xccaa22, 0x3366cc, 0xaa44aa, 0x22aaaa, 0xcccccc,
    0x666666, 0xff5555, 0x55ee66, 0xffee55, 0x6699ff, 0xee77ee, 0x55eeee, 0xffffff};
constexpr std::uint32_t swap_rb(std::uint32_t v) {
  return ((v & 0xff) << 16) | (v & 0xff00) | (v >> 16);
}
constexpr std::uint32_t rgbx_values[16] = {
    swap_rb(bgrx_values[0]),  swap_rb(bgrx_values[1]),  swap_rb(bgrx_values[2]),
    swap_rb(bgrx_values[3]),  swap_rb(bgrx_values[4]),  swap_rb(bgrx_values[5]),
    swap_rb(bgrx_values[6]),  swap_rb(bgrx_values[7]),  swap_rb(bgrx_values[8]),
    swap_rb(bgrx_values[9]),  swap_rb(bgrx_values[10]), swap_rb(bgrx_values[11]),
    swap_rb(bgrx_values[12]), swap_rb(bgrx_values[13]), swap_rb(bgrx_values[14]),
    swap_rb(bgrx_values[15])};
// 5-6-5: each channel c to round(c * (2^n - 1) / 255), red high.
constexpr std::uint32_t q(std::uint32_t c, std::uint32_t top) { return (c * top + 127) / 255; }
constexpr std::uint32_t to565(std::uint32_t bgrx) {
  return (q(bgrx >> 16, 31) << 11) | (q((bgrx >> 8) & 0xff, 63) << 5) | q(bgrx & 0xff, 31);
}
constexpr std::uint32_t to332(std::uint32_t bgrx) {
  return (q(bgrx >> 16, 7) << 5) | (q((bgrx >> 8) & 0xff, 7) << 2) | q(bgrx & 0xff, 3);
}
template <std::uint32_t (*F)(std::uint32_t)>
struct mapped {
  std::uint32_t values[16];
  constexpr mapped() : values{} {
    for (int i = 0; i < 16; ++i)
      values[i] = F(bgrx_values[i]);
  }
};
constexpr mapped<to565> rgb565_values{};
constexpr mapped<to332> rgb332_values{};

// The text the rendering cases write: a status line, a coloured line, box drawing and the
// symbols, a wrapped line and a malformed byte.
void write_sample(grid& g) {
  g.status("vtr 10.0.2.15 up 12s", {color::bright_white, color::blue});
  g.write("info ", {color::green, color::black});
  g.write("dhcp: lease ±1 ×2", {});
  g.end_line();
  g.write("┌─┐│└┘├┤┬┴┼←↑→↓·…°µ\xff", {color::yellow, color::black});
  g.end_line();
}
std::vector<row_spec> sample_rows(std::uint32_t columns) {
  (void)columns;
  return {
      {U"vtr 10.0.2.15 up 12s", {color::bright_white, color::blue}},
      {U"info dhcp: lease ±1 ×2", {}},
      {U"┌─┐│└┘├┤┬┴┼←↑→↓·…°µ\xfffd", {color::yellow, color::black}},
  };
}
// The second row's first five cells are green.
void colour_info(frame& want, std::uint32_t scale, const std::uint32_t (&values)[16]) {
  for (std::uint32_t c = 0; c < 5; ++c) {
    const auto& bits = bitmap(U"info "[c]);
    for (std::uint32_t py = 0; py < 16 * scale; ++py)
      for (std::uint32_t px = 0; px < 8 * scale; ++px) {
        const bool ink = (bits[py / scale] >> (7 - px / scale)) & 1;
        want.set(c * 8 * scale + px, 16 * scale + py,
                 values[static_cast<int>(ink ? color::green : color::black)]);
      }
  }
}

// A grid over `f` painted with the sample, against the expected image.
bool sample_matches(frame f, const std::uint32_t (&values)[16]) {
  frame want = f;
  std::vector<cell> cells(cells_needed(f.view()));
  grid g(f.view(), cells);
  write_sample(g);
  g.paint();
  want = expected(want, sample_rows(g.layout().columns), values);
  colour_info(want, g.layout().scale, values);
  return f.bytes == want.bytes;
}
} // namespace

TEST_CASE("text_grid: pixel formats refuse empty, split, wide, overlapping or outside masks") {
  CHECK(rgbx_8888.valid() && bgrx_8888.valid() && rgb565.valid() && rgb555.valid());
  CHECK(rgb_packed.valid() && rgb332.valid() && rgb444.valid());
  CHECK(!pixel_format{}.valid());
  CHECK(!pixel_format{0xff, 0xff00, 0, 4}.valid());        // no blue
  CHECK(!pixel_format{0x0f0f, 0xf000, 0xf0, 2}.valid());   // red in two runs
  CHECK(!pixel_format{0x1ff, 0x3e00, 0xc000, 2}.valid());  // red 9 bits wide
  CHECK(!pixel_format{0xff, 0x1f8, 0xff0000, 4}.valid());  // red and green overlap
  CHECK(!pixel_format{0xff, 0xff00, 0xff0000, 2}.valid()); // blue past 2 bytes
  CHECK(!pixel_format{0xff, 0xff00, 0xff0000, 0}.valid());
  CHECK(!pixel_format{0xff, 0xff00, 0xff0000, 5}.valid());
  CHECK(!pixel_format{0xff, 0xff00, 0x1fe00, 4}.valid());    // green and blue overlap
  CHECK(!pixel_format{0xff00, 0xff, 0xff, 4}.valid());       // green and blue the same
  CHECK(pixel_format{0xff000000u, 0xff00, 0xff, 4}.valid()); // red in the top byte
}

TEST_CASE("text_grid: a colour is each channel scaled to its mask, rounded, in place") {
  CHECK(rgbx_8888.encode({0x12, 0x34, 0x56}) == 0x563412u);
  CHECK(bgrx_8888.encode({0x12, 0x34, 0x56}) == 0x123456u);
  CHECK(rgb565.encode({0xff, 0x80, 0x00}) == 0xfc00u); // green 128 * 63 / 255 = 31.6 -> 32
  CHECK(rgb565.encode({0x04, 0x02, 0x05}) == 0x0001u); // 4 * 31 / 255 rounds to 0, 5 to 1
  CHECK(rgb555.encode({0xff, 0xff, 0xff}) == 0x7fffu);
  CHECK(rgb332.encode({0xff, 0x00, 0xff}) == 0xe3u);
  CHECK(pixel_format{0xff000000u, 0xff00, 0xff, 4}.encode({0x80, 1, 2}) == 0x80000102u);
}

TEST_CASE("text_grid: the palette's colours stay distinct in every format of 4 bits or more") {
  for (const pixel_format& f : {rgbx_8888, bgrx_8888, rgb565, rgb555, rgb444, rgb_packed}) {
    for (std::size_t i = 0; i < palette_size; ++i)
      for (std::size_t j = i + 1; j < palette_size; ++j)
        CHECK(f.encode(palette[i]) != f.encode(palette[j]));
  }
  for (std::size_t i = 0; i < palette_size; ++i)
    CHECK(bgrx_8888.encode(palette[i]) == bgrx_values[i]);
}

TEST_CASE("text_grid: BGR 8:8:8:8 paints the expected image") {
  CHECK(sample_matches(frame(640, 480, 640, bgrx_8888), bgrx_values));
}

TEST_CASE("text_grid: RGB 8:8:8:8 paints the expected image") {
  CHECK(sample_matches(frame(640, 480, 640, rgbx_8888), rgbx_values));
}

TEST_CASE("text_grid: a 5:6:5 bit-mask format paints the expected image") {
  CHECK(sample_matches(frame(320, 200, 320, rgb565), rgb565_values.values));
}

TEST_CASE("text_grid: a three-byte bit-mask format paints the expected image") {
  CHECK(sample_matches(frame(200, 100, 200, rgb_packed), rgbx_values));
}

TEST_CASE("text_grid: a one-byte 3:3:2 format paints the expected image") {
  CHECK(sample_matches(frame(200, 100, 200, rgb332), rgb332_values.values));
}

TEST_CASE("text_grid: at scale 2 each font pixel is 2 by 2, margins in the background") {
  CHECK(sample_matches(frame(2600, 1500, 2600, bgrx_8888), bgrx_values)); // 162 x 46 cells
}

TEST_CASE("text_grid: pixels past the width in each line's stride are never written") {
  frame f(203, 70, 211, bgrx_8888); // 25 by 4 cells, a 3-pixel right margin, 8 of stride
  std::vector<cell> cells(cells_needed(f.view()));
  grid g(f.view(), cells);
  write_sample(g);
  g.paint();
  for (std::uint32_t y = 0; y < f.h; ++y)
    for (std::size_t b = std::size_t{f.w} * 4; b < std::size_t{f.stride} * 4; ++b)
      CHECK(f.bytes[std::size_t{y} * f.stride * 4 + b] == std::byte{0xa5});
  frame want(203, 70, 211, bgrx_8888);
  want = expected(want, sample_rows(25), bgrx_values);
  colour_info(want, 1, bgrx_values);
  CHECK(f.bytes == want.bytes);
}

TEST_CASE("text_grid: what the framebuffer held before does not change what is painted") {
  frame a(320, 200, 320, bgrx_8888, std::byte{0x00});
  frame b(320, 200, 320, bgrx_8888, std::byte{0xff});
  for (frame* f : {&a, &b}) {
    std::vector<cell> cells(cells_needed(f->view()));
    grid g(f->view(), cells);
    write_sample(g);
    g.paint();
    g.write("more", {});
    g.paint();
  }
  CHECK(a.bytes == b.bytes);
}

TEST_CASE("text_grid: the cell storage may hold anything: every cell starts blank") {
  frame clean(320, 200, 320, bgrx_8888);
  frame dirty(320, 200, 320, bgrx_8888);
  std::vector<cell> zeroed(cells_needed(clean.view()));
  // Arbitrary memory, as platform::memory() gives: glyphs past the font, any colours.
  std::vector<cell> garbage(cells_needed(dirty.view()), cell{0xff, 0x5a});
  grid a(clean.view(), zeroed);
  grid b(dirty.view(), garbage);
  CHECK(garbage == zeroed); // both blank
  CHECK(garbage[0] != (cell{0xff, 0x5a}));
  a.paint();
  b.paint();
  CHECK(clean.bytes == dirty.bytes);
}

TEST_CASE("text_grid: a status line marked after a log row is painted too") {
  frame f(64, 64, 64, bgrx_8888); // 8 by 4 cells
  std::vector<cell> cells(cells_needed(f.view()));
  grid g(f.view(), cells);
  g.paint();
  for (std::uint32_t r = 0; r < 4; ++r)
    f.set(63, r * 16 + 15, 0xdeadbe);
  g.write("a", {});  // row 1
  g.status("s", {}); // row 0: the dirty range grows upwards
  g.paint();
  const auto poked = [&](std::uint32_t r) {
    std::uint32_t v = 0;
    std::memcpy(&v, &f.bytes[(std::size_t{r * 16 + 15} * 64 + 63) * 4], 4);
    return v == 0xdeadbe;
  };
  CHECK(!poked(0));
  CHECK(!poked(1));
  CHECK(poked(2));
  CHECK(g.stats().rows_painted == 4 + 2);
}

TEST_CASE("text_grid: paint draws only the rows that changed, every log row after a scroll") {
  frame f(64, 64, 64, bgrx_8888); // 8 by 4 cells
  std::vector<cell> cells(cells_needed(f.view()));
  grid g(f.view(), cells);
  CHECK(g.dirty());
  g.paint();
  CHECK(!g.dirty());
  CHECK(g.stats().paints == 1 && g.stats().rows_painted == 4);
  g.paint(); // nothing to do
  CHECK(g.stats().paints == 1);
  // Marks in every row: a paint redraws a row exactly when its mark is gone.
  const auto poke = [&] {
    for (std::uint32_t r = 0; r < 4; ++r)
      f.set(63, r * 16 + 15, 0xdeadbe);
  };
  const auto poked = [&](std::uint32_t r) {
    std::uint32_t v = 0;
    std::memcpy(&v, &f.bytes[(std::size_t{r * 16 + 15} * 64 + 63) * 4], 4);
    return v == 0xdeadbe;
  };
  poke();
  g.write("a", {});
  g.paint();
  CHECK(poked(0) && !poked(1) && poked(2) && poked(3));
  poke();
  g.status("s", {});
  g.paint();
  CHECK(!poked(0) && poked(1) && poked(2) && poked(3));
  poke();
  g.end_line();
  g.write("b", {});
  g.end_line();
  g.write("c", {}); // fills the log: rows 1 to 3 hold a, b, c; no scroll yet
  g.paint();
  CHECK(poked(0) && poked(1) && !poked(2) && !poked(3));
  poke();
  g.end_line();
  g.write("d", {}); // a scroll: every log row moves
  g.paint();
  CHECK(poked(0) && !poked(1) && !poked(2) && !poked(3));
  CHECK(g.stats().paints == 5 && g.stats().rows_painted == 4 + 1 + 1 + 2 + 3);
}
