// The text grid's cells: layout, glyph lookup, UTF-8 decoding, the status line, log lines,
// wrapping, scrolling and refusals. Pixels are text_grid_pixels_test.cpp.
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/text_grid/grid.hpp>
#include <vtr/text_grid/utf8.hpp>

using namespace vtr::text_grid;

namespace {
// A framebuffer of `w` by `h` 32-bit pixels and a grid over it.
struct fixture {
  std::vector<std::byte> pixels;
  std::vector<cell> cells;
  grid screen;
  fixture(std::uint32_t w, std::uint32_t h)
      : pixels(std::size_t{w} * h * 4), cells(cells_needed(view(w, h, pixels))),
        screen(view(w, h, pixels), cells) {}
  static framebuffer_view view(std::uint32_t w, std::uint32_t h, std::vector<std::byte>& p) {
    return {p.data(), w, h, w, bgrx_8888};
  }
};

// The code point a glyph draws (the font's table, searched linearly: an oracle apart
// from glyph_index's search).
char32_t drawn(glyph_id g) { return font_8x16::code_points[g]; }

// Screen row `row` of `g` as UTF-32 text, trailing spaces dropped.
std::u32string row_text(const grid& g, std::uint32_t row) {
  std::u32string s;
  for (std::uint32_t c = 0; c < g.layout().columns; ++c)
    s += drawn(g.at(row, c).glyph);
  while (!s.empty() && s.back() == U' ')
    s.pop_back();
  return s;
}

// The code points of `text` as decode_utf8 gives them, one after another.
std::u32string decode_all(std::string_view text) {
  std::u32string out;
  while (!text.empty()) {
    const decoded d = decode_utf8(text);
    out += d.code_point;
    text.remove_prefix(d.length);
  }
  return out;
}

// What a grid constructor threw, if anything.
struct refusal {
  bool thrown = false;
  vtr::errc code{};
  bool is_view_invalid = false, is_too_small = false, is_storage = false;
  std::string what;
};
using make_fn = void (*)(const framebuffer_view&, std::span<cell>);
void make_grid(const framebuffer_view& v, std::span<cell> s) { grid g(v, s); }
refusal try_make(const framebuffer_view& v, std::span<cell> s) {
  make_fn volatile fp = &make_grid;
  refusal r;
  try {
    fp(v, s);
  } catch (const vtr::invalid_argument& e) {
    r = {true,
         e.code(),
         e.is(error::view_invalid),
         e.is(error::view_too_small),
         e.is(error::storage_too_small),
         e.what()};
  }
  return r;
}
} // namespace

TEST_CASE("text_grid: the scale is the whole multiple of 1280 by 720, at least 1") {
  std::byte b{};
  const auto at = [&](std::uint32_t w, std::uint32_t h) {
    return layout_for({&b, w, h, w, bgrx_8888});
  };
  CHECK(at(640, 480) == grid_layout{1, 80, 30});
  CHECK(at(1024, 768) == grid_layout{1, 128, 48});
  CHECK(at(1279, 719) == grid_layout{1, 159, 44});
  CHECK(at(1280, 720) == grid_layout{1, 160, 45});
  CHECK(at(2560, 1440) == grid_layout{2, 160, 45});
  CHECK(at(2560, 1439) == grid_layout{1, 320, 89}); // the smaller ratio wins
  CHECK(at(2560, 720) == grid_layout{1, 320, 45});
  CHECK(at(3840, 2160) == grid_layout{3, 160, 45});
  CHECK(cells_needed({&b, 1024, 768, 1024, bgrx_8888}) == 128u * 48u);
}

TEST_CASE("text_grid: a view under 8 by 2 cells, or not valid, has no layout") {
  std::byte b{};
  CHECK(layout_for({&b, 64, 32, 64, bgrx_8888}) == grid_layout{1, 8, 2});
  CHECK(layout_for({&b, 63, 32, 63, bgrx_8888}) == grid_layout{});
  CHECK(layout_for({&b, 64, 31, 64, bgrx_8888}) == grid_layout{});
  CHECK(layout_for({nullptr, 640, 480, 640, bgrx_8888}) == grid_layout{});
  CHECK(layout_for({&b, 640, 480, 639, bgrx_8888}) == grid_layout{}); // stride < width
  CHECK(layout_for({&b, 640, 480, 640, pixel_format{}}) == grid_layout{});
  CHECK(cells_needed({&b, 63, 32, 63, bgrx_8888}) == 0u);
}

TEST_CASE("text_grid: a refused view or short storage throws invalid_argument") {
  std::vector<std::byte> p(640 * 480 * 4);
  std::vector<cell> cells(80 * 30);
  const framebuffer_view ok{p.data(), 640, 480, 640, bgrx_8888};
  CHECK(!try_make(ok, cells).thrown);

  auto r = try_make({nullptr, 640, 480, 640, bgrx_8888}, cells);
  CHECK(r.thrown && r.is_view_invalid && r.code == vtr::errc::invalid_argument);
  CHECK(r.what == "text_grid: the framebuffer view is not valid");
  r = try_make({p.data(), 32, 480, 32, bgrx_8888}, cells);
  CHECK(r.thrown && r.is_too_small && r.code == vtr::errc::invalid_argument);
  CHECK(r.what == "text_grid: the framebuffer holds too few cells for a grid");
  r = try_make(ok, std::span<cell>(cells).first(80 * 30 - 1));
  CHECK(r.thrown && r.is_storage && r.code == vtr::errc::invalid_argument);
  CHECK(r.what == "text_grid: fewer cells of storage than the grid needs");
  CHECK(&domain_of(error::view_invalid) == &grid_error_domain);
  CHECK(std::string_view(grid_error_domain.name) == "text_grid");
  CHECK(std::string_view(describe(static_cast<error>(0))) == "text_grid: unknown error");
}

TEST_CASE("text_grid: glyph lookup finds every font code point and U+FFFD for the rest") {
  for (std::size_t i = 0; i < font_8x16::glyph_count; ++i)
    CHECK(glyph_index(font_8x16::code_points[i]) == i);
  CHECK(drawn(glyph_index(U'A')) == U'A');
  CHECK(drawn(glyph_index(U'±')) == U'±');
  CHECK(drawn(glyph_index(U'×')) == U'×');
  CHECK(drawn(glyph_index(U'┼')) == U'┼');
  for (const char32_t absent : {U'\0', U'\n', U'\x1f', U'\x7f', U'\x9f', U'é', U'\x2501', U'\xfffe',
                                U'\x10ffff', char32_t{0x110000}})
    CHECK(glyph_index(absent) == font_8x16::replacement);
  CHECK(glyph_index(U'\xfffd') == font_8x16::replacement);
}

TEST_CASE("text_grid: UTF-8 decodes one to four bytes") {
  CHECK(decode_all("a\xc2\xb1\xe2\x94\xbc\xf0\x9f\x98\x80") == U"a±┼\x1f600");
  CHECK(decode_all("\xc2\x80\xdf\xbf") == U"\x80\x7ff");
  CHECK(decode_all("\xe0\xa0\x80\xef\xbf\xbf") == U"\x800\xffff");
  CHECK(decode_all("\xed\x9f\xbf\xee\x80\x80") == U"\xd7ff\xe000"); // around the surrogates
  CHECK(decode_all("\xf0\x90\x80\x80\xf4\x8f\xbf\xbf") == U"\x10000\x10ffff");
  CHECK(decode_utf8("").length == 0);
  const decoded d = decode_utf8("\xe2\x94\xbcz");
  CHECK(d.code_point == U'┼' && d.length == 3 && !d.malformed);
}

TEST_CASE("text_grid: ill-formed UTF-8 is one U+FFFD per maximal subpart") {
  constexpr char32_t r = replacement_character;
  // Unicode 15.0 Table 3-8: U+FFFD for each maximal subpart.
  CHECK(decode_all("a\xf1\x80\x80\xe1\x80\xc2"
                   "b\x80"
                   "c\x80\xbf"
                   "d") == std::u32string{U'a', r, r, r, U'b', r, U'c', r, r, U'd'});
  CHECK(decode_all("\xc0\xaf") == std::u32string{r, r}); // overlong, C0 starts nothing
  CHECK(decode_all("\xc1\xbf") == std::u32string{r, r});
  CHECK(decode_all("\xe0\x80\xaf") == std::u32string{r, r, r}); // overlong three bytes
  CHECK(decode_all("\xe0\x9f\xbf") == std::u32string{r, r, r});
  CHECK(decode_all("\xf0\x8f\xbf\xbf") == std::u32string{r, r, r, r}); // overlong four
  CHECK(decode_all("\xed\xa0\x80") == std::u32string{r, r, r});        // a surrogate
  CHECK(decode_all("\xf4\x90\x80\x80") == std::u32string{r, r, r, r}); // past U+10FFFF
  CHECK(decode_all("\xf5\x80") == std::u32string{r, r});
  CHECK(decode_all("\xff\xfe") == std::u32string{r, r});
  CHECK(decode_all("\xe2\x94") == std::u32string{r}); // cut short: one
  CHECK(decode_all("\xf0\x9f\x98") == std::u32string{r});
  CHECK(decode_all("\xe2\x94z") == std::u32string{r, U'z'}); // the next byte kept
  CHECK(decode_all("\xc2\xc2\xb1") == std::u32string{r, U'±'});
  const decoded d = decode_utf8("\xe2\x94");
  CHECK(d.malformed && d.length == 2 && d.code_point == r);
  CHECK(decode_utf8("\xf4\x8f\xbf\xbf").length == 4); // the last bytes' range is 80 to BF
  CHECK(decode_utf8("\xf1\x80\x80\xc0").length == 3);
}

TEST_CASE("text_grid: log lines go down from the row under the status line") {
  fixture f(640, 480);
  f.screen.write("first", {});
  f.screen.end_line();
  f.screen.write("second ", {});
  f.screen.write("half", {color::red, color::black});
  f.screen.end_line();
  CHECK(row_text(f.screen, 0) == U"");
  CHECK(row_text(f.screen, 1) == U"first");
  CHECK(row_text(f.screen, 2) == U"second half");
  CHECK(row_text(f.screen, 3) == U"");
  CHECK(unpack(f.screen.at(2, 0).colors) == attribute{});
  CHECK(unpack(f.screen.at(2, 7).colors) == attribute{color::red, color::black});
  CHECK(f.screen.stats().lines == 2 && f.screen.stats().rows_started == 2 &&
        f.screen.stats().wraps == 0);
}

TEST_CASE("text_grid: a newline in the text ends the line; an empty line is a blank row") {
  fixture f(640, 480);
  f.screen.write("one\ntwo\n\nfour", {});
  f.screen.end_line();
  f.screen.end_line();
  f.screen.write("six\tsix", {});
  CHECK(row_text(f.screen, 1) == U"one");
  CHECK(row_text(f.screen, 2) == U"two");
  CHECK(row_text(f.screen, 3) == U"");
  CHECK(row_text(f.screen, 4) == U"four");
  CHECK(row_text(f.screen, 5) == U"");
  CHECK(row_text(f.screen, 6) == U"six six");
  CHECK(f.screen.stats().lines == 5 && f.screen.stats().rows_started == 6);
}

TEST_CASE("text_grid: a long line wraps onto indented rows") {
  fixture f(64, 64);              // 8 columns, 4 rows: 3 log rows
  f.screen.write("abcdefgh", {}); // exactly a row: no wrap yet
  CHECK(f.screen.stats().wraps == 0);
  f.screen.write("ijklmnopq", {});
  f.screen.end_line();
  CHECK(row_text(f.screen, 1) == U"abcdefgh");
  CHECK(row_text(f.screen, 2) == U"  ijklmn");
  CHECK(row_text(f.screen, 3) == U"  opq");
  CHECK(f.screen.stats().wraps == 2 && f.screen.stats().rows_started == 3);
  CHECK(unpack(f.screen.at(2, 0).colors) == attribute{}); // the indent is blank
}

TEST_CASE("text_grid: a full log scrolls up a row for each new row") {
  fixture f(64, 64); // 3 log rows
  for (const char* line : {"l1", "l2", "l3", "l4", "l5"}) {
    f.screen.write(line, {});
    f.screen.end_line();
  }
  f.screen.status("status", {});
  CHECK(row_text(f.screen, 0) == U"status");
  CHECK(row_text(f.screen, 1) == U"l3");
  CHECK(row_text(f.screen, 2) == U"l4");
  CHECK(row_text(f.screen, 3) == U"l5");
  CHECK(f.screen.stats().scrolls == 2);
  // A wrap scrolls too, and the new bottom row starts blank.
  f.screen.write("123456789", {});
  CHECK(row_text(f.screen, 1) == U"l5");
  CHECK(row_text(f.screen, 2) == U"12345678");
  CHECK(row_text(f.screen, 3) == U"  9");
  CHECK(f.screen.stats().scrolls == 4);
  CHECK(row_text(f.screen, 0) == U"status");
}

TEST_CASE("text_grid: the ring wraps around many times and keeps the newest rows in order") {
  fixture f(64, 80); // 5 rows: 4 log rows
  for (int i = 0; i < 1000; ++i) {
    f.screen.write(std::to_string(i), {});
    f.screen.end_line();
  }
  CHECK(row_text(f.screen, 1) == U"996");
  CHECK(row_text(f.screen, 2) == U"997");
  CHECK(row_text(f.screen, 3) == U"998");
  CHECK(row_text(f.screen, 4) == U"999");
  CHECK(f.screen.stats().scrolls == 996);
}

TEST_CASE("text_grid: the status line is cut at the last column and padded in its colours") {
  fixture f(64, 64);
  const attribute bar{color::bright_white, color::blue};
  f.screen.status("0123456789", bar);
  CHECK(row_text(f.screen, 0) == U"01234567");
  f.screen.status("ab", bar);
  CHECK(row_text(f.screen, 0) == U"ab");
  CHECK(unpack(f.screen.at(0, 7).colors) == bar);
  f.screen.status("a\nb\tc", {});
  CHECK(row_text(f.screen, 0) == U"a\xfffd"
                                 U"b c");
  CHECK(row_text(f.screen, 1) == U""); // the log is untouched
  CHECK(f.screen.stats().rows_started == 0 && f.screen.stats().replaced == 1);
}

TEST_CASE("text_grid: malformed text, controls and absent characters draw as U+FFFD") {
  fixture f(640, 480);
  f.screen.write("a\xff"
                 "b\x01"
                 "c\xe2\x94"
                 "d\xc3\xa9"
                 "e\x7f",
                 {});
  CHECK(row_text(f.screen, 1) == U"a\xfffd"
                                 U"b\xfffd"
                                 U"c\xfffd"
                                 U"d\xfffd"
                                 U"e\xfffd");
  CHECK(f.screen.stats().replaced == 5);
}

namespace {
// A scroll on `f`'s grid (the log full, then one more line): every log row dirty.
void scroll(fixture& f) {
  for (std::uint32_t i = 0; i <= f.screen.log_rows(); ++i)
    f.screen.write("line\n", attribute{});
}
} // namespace

TEST_CASE("text_grid: a paint pass draws at most paint_pass_pixels, at any framebuffer size") {
  // AAVMF's 800x600, q35's 1024x768, 1920x1080, and 3840x2160 at scale 3.
  const std::uint32_t sizes[][2] = {{800, 600}, {1024, 768}, {1920, 1080}, {3840, 2160}};
  for (const auto& size : sizes) {
    fixture f(size[0], size[1]);
    const grid_layout& at = f.screen.layout();
    const std::size_t row_pixels = std::size_t{size[0]} * 16 * at.scale;
    const std::uint32_t pass = f.screen.pass_rows();
    CHECK(pass >= 1);
    CHECK(std::size_t{pass} * row_pixels <= paint_pass_pixels || pass == 1);
    CHECK((std::size_t{pass} + 1) * row_pixels > paint_pass_pixels); // as many as fit
    f.screen.paint();                                                // the first paint, in passes
    REQUIRE(!f.screen.dirty());
    scroll(f);
    const std::uint64_t before = f.screen.stats().rows_painted;
    CHECK(f.screen.paint_pass()); // more to do: the log is more than a pass
    CHECK_EQ(f.screen.stats().rows_painted - before, std::uint64_t{pass});
    // The rest, a pass at a time: the log rows, each once.
    std::uint32_t passes = 1;
    while (f.screen.paint_pass() && passes < 1000) // bounded
      ++passes;
    ++passes; // the last, which returned false
    CHECK_EQ(f.screen.stats().rows_painted - before, std::uint64_t{f.screen.log_rows()});
    CHECK_EQ(passes, (f.screen.log_rows() + pass - 1) / pass);
    CHECK(passes <= f.screen.passes_per_screen());
  }
}

TEST_CASE("text_grid: the first paint fills the background a pass at a time, then the rows") {
  fixture f(1024, 768);
  const std::uint32_t lines = f.screen.pass_rows() * 16 * f.screen.layout().scale;
  CHECK(f.screen.paint_pass());
  CHECK(!f.screen.painted());
  CHECK_EQ(f.screen.stats().rows_painted, 0u);
  CHECK_EQ(f.screen.stats().passes, 1u);
  std::uint32_t passes = 1;
  while (!f.screen.painted() && passes < 1000) { // bounded
    CHECK(f.screen.paint_pass());
    ++passes;
  }
  CHECK_EQ(passes, (768 + lines - 1) / lines);
  CHECK_EQ(passes, f.screen.passes_per_screen());
  CHECK(f.screen.dirty()); // every row is left to draw
  f.screen.paint();
  CHECK_EQ(f.screen.stats().rows_painted, std::uint64_t{f.screen.layout().rows});
  CHECK_EQ(f.screen.stats().paints, 1u);
}

TEST_CASE("text_grid: a paint in passes leaves the framebuffer as one paint does") {
  fixture whole(1024, 768), passes(1024, 768);
  for (fixture* f : {&whole, &passes}) {
    f->screen.status("status", attribute{color::bright_white, color::blue});
    scroll(*f);
  }
  whole.screen.paint();
  while (passes.screen.paint_pass()) {
    // Between two passes a write marks more rows: they are drawn too.
    if (passes.screen.stats().passes == 8)
      passes.screen.write("late\n", attribute{color::red, color::black});
  }
  whole.screen.write("late\n", attribute{color::red, color::black});
  whole.screen.paint();
  CHECK(whole.pixels == passes.pixels);
}
