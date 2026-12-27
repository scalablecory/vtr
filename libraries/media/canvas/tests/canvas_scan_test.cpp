// The zoned display's scan code (zoned_config::scan_code, the corner zoned_sink::paint takes): the
// QR code drawn at the bottom right of the last row of zones, a module a square of
// layout::code_module pixels, dark on light with its quiet zone, read back from the framebuffer
// module by module; its caption; in the Time zone's band with the zones side by side (1280 by 800),
// in a column beside the stacked Network and Time (800 by 600), its caption alone on a screen too
// short for it (640 by 400); no zone's text under it; drawn again only when the code or the caption
// changes; an IPv6 address's version 3 code, for which the corner grows and then shrinks back, and
// none past scan_max_version; none without the config's corner; the config's refusal of a last row
// too short for it.
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>
#include <vtr/canvas/zoned_layout.hpp>
#include <vtr/canvas/zoned_sink.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/qr/qr.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::canvas;

namespace {

struct manual_clock {
  time::instant at{};
  time::instant now() const noexcept { return at; }
};

constexpr lane_category other[] = {
    {.category = log::cat::dns.id, .name = "DNS", .ink = 0x5fd0d8, .zone = 1},
    {.category = log::cat::ntp.id, .name = "NTP", .ink = 0xb79cff, .zone = 2},
};
constexpr lane_spec lanes[] = {
    {.category = log::cat::http.id, .name = "HTTP", .ink = 0x7aaeff, .zone = 0, .served = true},
    {.category = log::cat::tls.id, .name = "TLS", .ink = 0x6fd6a8, .zone = 0},
    {.category = log::cat::net.id, .name = "NET", .ink = 0xf5b26b, .zone = 1},
    {.name = "OTHER", .ink = 0xa9b4c4, .categories = other},
};
// hello-web's zones: Web over Network and Time, these side by side.
constexpr zone_spec zones[] = {{"Web", 9}, {"Network", 9}, {.name = "Time", .beside = true}};
constexpr zoned_config with_code{.lanes = lanes, .zones = zones, .scan_code = true};
constexpr zoned_config without_code{.lanes = lanes, .zones = zones};

using zoned_logger = log::logger<log::config, log::sinks<zoned_sink&>>;

// A screen `wide` by `high` (BGR, as QEMU's), its sink over `config`, the scan code's corner
// each paint gives it, and a logger.
struct screen {
  screen(const zoned_config& config, std::uint32_t w = 1280, std::uint32_t h = 800)
      : wide(w), high(h), back(std::size_t(w) * std::size_t(h)),
        front(std::size_t(w) * std::size_t(h) * 4),
        sink{surface(back, w, h, w), {front.data(), w, h, w, text_grid::bgrx_8888}, config} {}
  std::uint32_t wide, high;
  std::vector<std::uint32_t> back;
  std::vector<std::byte> front;
  scan_corner corner;
  zoned_sink sink;
  manual_clock clock;
  zoned_logger lg{time::clock_ref(clock), log::sinks<zoned_sink&>(sink)};
  const void* shown = nullptr; // the symbol the corner was last given (show)

  // As the host does each second: the corner given `code` when it is another symbol than
  // before (null: none), and `caption`.
  template <class Symbol>
  void show(const Symbol* code, std::string_view caption) {
    if (code != shown)
      corner.code(code != nullptr ? code->view() : qr::modules{});
    shown = code;
    corner.caption(caption);
  }
  void show(std::nullptr_t, std::string_view caption) {
    show(static_cast<const qr::symbol<2>*>(nullptr), caption);
  }

  bool paint() {
    lg.drain_some(256);
    return sink.paint(clock.at, &corner);
  }
  // The framebuffer's pixel (x, y) as 0xRRGGBB.
  [[nodiscard]] std::uint32_t pixel(std::int32_t x, std::int32_t y) const {
    std::uint32_t v = 0;
    for (int i = 0; i < 3; ++i)
      v |= std::uint32_t{static_cast<std::uint8_t>(
               front[(std::size_t(y) * std::size_t(wide) + std::size_t(x)) * 4 + std::size_t(i)])}
           << (8 * i);
    return v;
  }
};

// The code's square with its quiet zone at scale 1, and the corner's size: the square, the
// caption's gap and the caption under it, layout::code_width wide.
constexpr std::int32_t square =
    (qr::size_of(scan_base_version) + 2 * layout::code_quiet) * layout::code_module;
constexpr std::int32_t corner_high = square + layout::code_caption_gap + layout::caption_height;
static_assert(square == 132 && corner_high == 152);

// Where a screen puts the corner (its top left) and the square (at the corner's top right),
// at scale 1, worked out from zoned_layout.hpp's distances: the waterfall's four lanes end at
// 181 and the zones start 12 below; the zones end 14 above the screen's foot, 10 apart.
struct place {
  std::int32_t left, top; // the corner's
  [[nodiscard]] constexpr std::int32_t square_left() const {
    return left + layout::code_width - square;
  }
};
// 1280 by 800, side by side: the rows of zones 291 and 292 tall from 193; Time's area at x
// 645, 615 wide, from 494; its body from 653 to 1252 across, 524 to 778 down: the corner at
// its bottom right.
constexpr place beside{1252 - layout::code_width, 778 - corner_high};
// 800 by 600, stacked: the second row 192 tall from 394, from x 20 to 780; the corner its
// right column, at its foot.
constexpr place stacked{780 - layout::code_width, 586 - corner_high};
// 640 by 400, stacked: the second row 92 tall from 294, under the code's 152: the caption
// alone at the column's foot.
constexpr place small{620 - layout::code_width, 386 - layout::caption_height};

// The centre of module (x, y) of the code.
constexpr std::int32_t centre(int at) {
  return (layout::code_quiet + at) * layout::code_module + layout::code_module / 2;
}

// How many of `code`'s modules (its quiet zone's too) the screen shows wrong at `at`: each
// dark one in the ground's colour and each light one in the text's.
template <class Symbol>
int differing(const screen& s, const Symbol& code, const place& at) {
  const zoned_palette colors;
  int wrong = 0;
  for (int y = -layout::code_quiet; y < code.size() + layout::code_quiet; ++y)
    for (int x = -layout::code_quiet; x < code.size() + layout::code_quiet; ++x) {
      const bool inside = x >= 0 && y >= 0 && x < code.size() && y < code.size();
      const std::uint32_t want = inside && code.dark(x, y) ? colors.ground : colors.text;
      wrong += s.pixel(at.square_left() + centre(x), at.top + centre(y)) == want ? 0 : 1;
    }
  return wrong;
}

// The pixels of `ink` in the rectangle from (left, top), `w` by `h`.
int count(const screen& s, std::uint32_t ink, std::int32_t left, std::int32_t top, std::int32_t w,
          std::int32_t h) {
  int n = 0;
  for (std::int32_t y = top; y < top + h; ++y)
    for (std::int32_t x = left; x < left + w; ++x)
      n += s.pixel(x, y) == ink ? 1 : 0;
  return n;
}

// Whether the caption's colour is in the caption's row of a corner at `at` (under the square,
// or at the corner's top when it holds the caption alone).
bool caption_drawn(const screen& s, const place& at, bool whole = true) {
  const zoned_palette colors;
  const std::int32_t top = whole ? at.top + square + layout::code_caption_gap : at.top;
  return count(s, colors.text_soft, at.left, top, layout::code_width, layout::caption_height) > 0;
}

// Fills every zone with lines whose text runs to their rows' right ends: a long label and a
// state, ended (a duration at the row's right), so a row that reached the corner would draw
// there.
void fill_zones(screen& s) {
  for (int i = 0; i < 16; ++i) {
    auto web = s.lg.start<log::cat::http, "GET /a-long-path-that-runs-past-the-column">();
    web.done<"200 OK, and a state as long as its column holds">();
    auto net = s.lg.start<log::cat::dns, "A a-long-name.example.com">();
    net.done<"10.0.0.9, and a state as long as its column holds">();
    auto time = s.lg.start<log::cat::ntp, "query a-long-name.example.com">();
    time.done<"stratum 2, and a state as long as its column holds">();
  }
}

// The pixels in the corner at `at` that are not its background, the code's two colours or
// the caption's: a zone's text (rows, marks, durations) under it.
int foreign(const screen& s, const place& at, std::int32_t high, std::uint32_t ground) {
  const zoned_palette colors;
  int n = 0;
  for (std::int32_t y = at.top; y < at.top + high; ++y)
    for (std::int32_t x = at.left; x < at.left + layout::code_width; ++x) {
      const std::uint32_t p = s.pixel(x, y);
      n += p == ground || p == colors.ground || p == colors.text || p == colors.text_soft ? 0 : 1;
    }
  return n;
}

// The host's codes: version 2 at level M for an IPv4 address, version 3 at level L for an
// IPv6 one in brackets.
using symbol = qr::symbol<scan_max_version>;
symbol code_of(std::string_view url) {
  return *qr::encode<scan_max_version>(url, {.min_version = scan_base_version});
}
symbol code6_of(std::string_view url) {
  return *qr::encode<scan_max_version>(url,
                                       {.level = qr::ecc::low, .min_version = scan_max_version});
}

} // namespace

TEST_CASE("zoned display: side by side, the scan code is in the Time zone's corner, module "
          "for module, with its caption, and no zone's text under it") {
  screen s(with_code);
  REQUIRE(s.sink.drawing());
  fill_zones(s);
  const symbol code = code_of("http://192.168.100.31");
  s.show(&code, "vtr.local");
  CHECK(s.paint());
  CHECK_EQ(differing(s, code, beside), 0);
  CHECK(caption_drawn(s, beside));
  // Another address's code, read against this one's, differs: the check reads the screen.
  CHECK(differing(s, code_of("http://10.0.2.15"), beside) > 0);
  // The corner is in the Time zone's band, and nothing of the rows is in it.
  const zoned_palette colors;
  CHECK_EQ(s.pixel(beside.left + 2, beside.top + 2), colors.panel);
  CHECK_EQ(foreign(s, beside, corner_high, colors.panel), 0);
  // The Time zone's rows stop short of it: their durations end before its left edge, where
  // they are drawn.
  CHECK(count(s, colors.text_faint, beside.left - 120, 524, 120, 254) > 0);
  // The waterfall's tracks run to the screen's margin, less the live counts' column: the
  // first lane's, idle, at its middle row (78 + 3 + 4), past where the old corner began.
  CHECK_EQ(s.pixel(1280 - layout::margin - layout::lane_counts - 40, 85), colors.track);
}

TEST_CASE("zoned display: Time's rows above the scan code keep the zone's whole width, and "
          "those beside it stop short of it") {
  screen s(with_code);
  REQUIRE(s.sink.drawing());
  fill_zones(s);
  const symbol code = code_of("http://192.168.100.31");
  s.show(&code, "vtr.local");
  CHECK(s.paint());
  // Time's 12 rows end at the body's foot (778), each 21 high: rows 0 to 3 (526 to 610) are
  // above the corner's top (626), rows 4 to 11 beside it.
  const zoned_palette colors;
  const std::int32_t rows_top = 778 - 12 * layout::row_height, above = 4 * layout::row_height;
  REQUIRE(rows_top + above <= beside.top);
  REQUIRE(rows_top + above + layout::row_height > beside.top);
  // Above it: each row drawn whole, its duration at the zone's right end, over the corner's
  // columns; row 4, the first beside it, has none there.
  // (fill_zones's lines fill Time's rows from 2 down.)
  for (std::int32_t row = 2; row < 4; ++row)
    CHECK(count(s, colors.text_faint, beside.left, rows_top + row * layout::row_height,
                layout::code_width, layout::row_height) > 0);
  CHECK_EQ(count(s, colors.text_faint, beside.left, rows_top + above, layout::code_width,
                 layout::row_height),
           0);
  // Beside it: their durations end left of it.
  CHECK(count(s, colors.text_faint, beside.left - 120, rows_top + above, 120, layout::row_height) >
        0);
  CHECK_EQ(foreign(s, beside, corner_high, colors.panel), 0);
}

TEST_CASE("zoned display: stacked, the scan code is in a column beside Network and Time, "
          "which stop short of it") {
  screen s(with_code, 800, 600);
  REQUIRE(s.sink.drawing());
  fill_zones(s);
  const symbol code = code_of("http://192.168.100.31");
  s.show(&code, "vtr.local");
  CHECK(s.paint());
  CHECK_EQ(differing(s, code, stacked), 0);
  CHECK(caption_drawn(s, stacked));
  // On the ground, beside the bands; nothing of them or their rows in the column, from the
  // row's top to its foot.
  const zoned_palette colors;
  CHECK_EQ(s.pixel(stacked.left + 2, stacked.top + 2), colors.ground);
  CHECK_EQ(foreign(s, {stacked.left, 394}, 192, colors.ground), 0);
  CHECK(count(s, colors.border, stacked.left - 40, 394, 40, 192) > 0); // the bands' edges
}

TEST_CASE("zoned display: a screen too short for the scan code draws its caption alone, and "
          "the status bar's address") {
  screen s(with_code, 640, 400);
  REQUIRE(s.sink.drawing());
  fill_zones(s);
  const symbol code = code_of("http://192.168.100.31");
  s.show(&code, "vtr.local");
  s.sink.status("vtr  192.168.100.31  12:00:00 UTC");
  CHECK(s.paint());
  CHECK(caption_drawn(s, small, false));
  const zoned_palette colors;
  CHECK_EQ(foreign(s, small, layout::caption_height, colors.ground), 0);
  // No square: the code's light modules are nowhere in the second row's right part.
  CHECK_EQ(count(s, colors.text, small.left, 294, layout::code_width, 92), 0);
  // The status bar shows the address: its text from the margin, "vtr  " and then it.
  const std::int32_t address = layout::margin + 5 * 8;
  CHECK(count(s, colors.text, address, 0, 13 * 8, layout::status_height) > 60);
  // One row higher holds the code: 800 by 520 does, 800 by 519 does not.
  screen tall(with_code, 800, 520), short_one(with_code, 800, 519);
  tall.show(&code, "vtr.local");
  short_one.show(&code, "vtr.local");
  tall.paint();
  short_one.paint();
  CHECK_EQ(differing(tall, code, {780 - layout::code_width, 506 - corner_high}), 0);
  CHECK(differing(short_one, code, {780 - layout::code_width, 505 - corner_high}) > 0);
  CHECK(caption_drawn(short_one, {780 - layout::code_width, 505 - layout::caption_height}, false));
}

TEST_CASE("zoned display: a scan code asked for again draws nothing, and a new one is drawn "
          "in its place") {
  screen s(with_code);
  const symbol first = code_of("http://192.168.100.31");
  const symbol second = code_of("http://10.0.2.15");
  s.show(&first, "vtr.local");
  s.paint();
  const std::uint64_t pixels = s.sink.stats().pixels_presented;
  s.show(&first, "vtr.local"); // each second, the same
  CHECK(!s.sink.dirty(&s.corner));
  s.show(&second, "vtr.local");
  CHECK(s.sink.dirty(&s.corner));
  CHECK(!s.sink.dirty()); // only the corner changed
  CHECK(s.paint());
  CHECK(s.sink.stats().pixels_presented > pixels);
  CHECK_EQ(differing(s, second, beside), 0);
  // A new caption alone is drawn too, of another length or of the same.
  s.show(&second, "vtr-2.local");
  CHECK(s.sink.dirty(&s.corner));
  s.paint();
  s.show(&second, "vtr-3.local");
  CHECK(s.sink.dirty(&s.corner));
  s.paint();
  // No code, given twice: the second draws nothing.
  s.show(nullptr, "vtr-3.local");
  CHECK(s.sink.dirty(&s.corner));
  s.paint();
  s.show(nullptr, "vtr-3.local");
  CHECK(!s.sink.dirty(&s.corner));
}

TEST_CASE("zoned display: without a code the corner is blank but for its caption") {
  screen s(with_code);
  const symbol code = code_of("http://192.168.100.31");
  s.show(&code, "vtr.local");
  s.paint();
  s.show(nullptr, "vtr.local"); // the lease given up
  CHECK(s.paint());
  const zoned_palette colors;
  CHECK_EQ(s.pixel(beside.square_left() + centre(-1), beside.top + centre(-1)), colors.panel);
  CHECK(caption_drawn(s, beside));
}

// An IPv6 address's code, version 3: the corner as tall as its square (29 modules and the
// quiet zone) and the caption, at the same foot as the usual one.
constexpr std::int32_t square6 =
    (qr::size_of(scan_max_version) + 2 * layout::code_quiet) * layout::code_module;
constexpr std::int32_t corner6_high = square6 + layout::code_caption_gap + layout::caption_height;
static_assert(square6 == 148 && corner6_high == 168);
// How many of `code`'s modules the screen shows wrong with its square's top left at `left`,
// `top`.
int differing_at(const screen& s, const symbol& code, std::int32_t left, std::int32_t top) {
  return differing(s, code, place{left - layout::code_width + square, top});
}
constexpr std::string_view url6 = "http://[fd00:dead:beef:cafe:5054:ff:fe12:3456]/";

TEST_CASE("zoned display: an IPv6 address's version 3 code grows the corner, side by side and "
          "stacked, and a version 2 one shrinks it back") {
  const symbol code6 = code6_of(url6);
  REQUIRE(code6.version() == 3);
  const symbol code = code_of("http://192.168.100.31");
  REQUIRE(code.version() == 2);
  const zoned_palette colors;
  // 1280 by 800: Time's body ends at 778 and 1252; the square at the corner's top right.
  screen s(with_code);
  fill_zones(s);
  s.sink.status("vtr  fd00:dead:beef:cafe:5054:ff:fe12:3456");
  s.show(&code, "vtr.local");
  CHECK(s.paint());
  CHECK_EQ(differing(s, code, beside), 0);
  s.show(&code6, "vtr.local"); // the lease lost, the IPv6 address's code
  CHECK(s.paint());
  CHECK_EQ(differing_at(s, code6, 1252 - square6, 778 - corner6_high), 0);
  // Drawn again over the new frame: Time's rows beside the corner, and the status bar.
  CHECK(count(s, colors.text_faint, 1252 - layout::code_width - 120, 778 - corner6_high, 120,
              corner6_high) > 0);
  CHECK(count(s, colors.text, layout::margin, 0, 200, layout::status_height) > 60);
  CHECK(count(s, colors.text_soft, 1252 - layout::code_width, 778 - layout::caption_height,
              layout::code_width, layout::caption_height) > 0);
  // Nothing of Time's rows under the grown corner.
  CHECK_EQ(foreign(s, {1252 - layout::code_width, 778 - corner6_high}, corner6_high, colors.panel),
           0);
  // Back to an IPv4 address: the usual corner, and none of the larger one's square above it.
  s.show(&code, "vtr.local");
  CHECK(s.paint());
  CHECK_EQ(differing(s, code, beside), 0);
  CHECK_EQ(count(s, colors.text, 1252 - square6, 778 - corner6_high, square6, square6 - square), 0);
  // 800 by 600, stacked: the column's corner at the row's foot (586) and the margin (780).
  screen narrow(with_code, 800, 600);
  fill_zones(narrow);
  narrow.show(&code6, "vtr.local");
  CHECK(narrow.paint());
  CHECK_EQ(differing_at(narrow, code6, 780 - square6, 586 - corner6_high), 0);
  CHECK_EQ(foreign(narrow, {780 - layout::code_width, 394}, 192, colors.ground), 0);
}

TEST_CASE("zoned display: a code given before the sink's first paint is drawn at its own size") {
  const symbol code6 = code6_of(url6);
  screen s(with_code);
  s.show(&code6, "vtr.local");
  CHECK(s.paint());
  CHECK_EQ(differing_at(s, code6, 1252 - square6, 778 - corner6_high), 0);
  // The usual code's place reads it wrong: the check reads where the square is.
  CHECK(differing(s, code6, beside) > 0);
  // A code past scan_max_version, which the corner's width does not hold: none drawn.
  const auto code4 = *qr::encode<4>(url6, {.min_version = 4});
  REQUIRE(code4.version() == 4);
  s.show(&code4, "vtr.local");
  CHECK(s.paint());
  const zoned_palette colors;
  CHECK_EQ(count(s, colors.text, 1252 - layout::code_width, 778 - corner6_high, layout::code_width,
                 square6),
           0);
}

TEST_CASE("zoned display: an 800-wide screen's whole-width rows show their start times to the "
          "second and the narrow state; rows beside the code's column or another zone none") {
  // The start column: from the mark's right (28 + 4 + 14) and 10 on, 12 glyphs (9 when
  // short), in the faint colour, which a zone's header summary has too ("idle", the lines all
  // ended): each count is set against the same screen with no lines. The starts are
  // uptimes, "+0.000" (6 glyphs), "+0" to the second.
  constexpr std::int32_t start_left = 56, start_width = 12 * 8, second = start_left + 2 * 8;
  const zoned_palette colors;
  const auto drawn = [&](std::uint32_t w, std::uint32_t h, std::uint32_t ink, std::int32_t left,
                         std::int32_t width, std::int32_t top, std::int32_t high) {
    screen lines(with_code, w, h), none(with_code, w, h);
    fill_zones(lines);
    lines.paint();
    none.paint();
    return count(lines, ink, left, top, width, high) - count(none, ink, left, top, width, high);
  };
  const auto starts = [&](std::uint32_t w, std::uint32_t h, std::int32_t top, std::int32_t high) {
    return drawn(w, h, colors.text_faint, start_left, start_width, top, high);
  };
  // 800 by 600: Web, the whole width (744 of row), from 193 to the second row (394), has
  // them, to the second: nothing past "+0"; Network and Time, stacked beside the code's
  // column (584 wide), none.
  CHECK(starts(800, 600, 193, 394 - 193) > 0);
  CHECK_EQ(drawn(800, 600, colors.text_faint, second, start_width - 2 * 8, 193, 394 - 193), 0);
  CHECK_EQ(starts(800, 600, 394, 192), 0);
  // The category ("HTTP", in its lane's ink) 10 after the short column, from 138.
  CHECK(drawn(800, 600, lanes[0].ink, 138, 162 - 138, 193, 394 - 193) > 0);
  // The narrow state column, from 502 (772 - 4 - 64 - 10 - 24 glyphs): the label runs to
  // 492, and nothing in the state's colour lies between (the wide one would start at 470).
  CHECK_EQ(drawn(800, 600, colors.text_soft, 470, 502 - 470, 193, 394 - 193), 0);
  CHECK(drawn(800, 600, colors.text_soft, 502, 8 * 8, 193, 394 - 193) > 0);
  // 1280 by 800: Web, whole, has them to the millisecond; Network beside Time (599 wide),
  // none.
  CHECK(starts(1280, 800, 193, 494 - 193) > 0);
  CHECK(drawn(1280, 800, colors.text_faint, second, start_width - 2 * 8, 193, 494 - 193) > 0);
  CHECK_EQ(starts(1280, 800, 494, 786 - 494), 0);
}

TEST_CASE("zoned display: a config without scan_code draws no code, and the Time zone's rows "
          "run under where it would be") {
  screen s(without_code);
  fill_zones(s);
  const symbol code = code_of("http://192.168.100.31");
  s.show(&code, "vtr.local");
  s.paint();
  const zoned_palette colors;
  CHECK(differing(s, code, beside) > 0);
  CHECK(s.pixel(beside.square_left() + centre(-1), beside.top + centre(-1)) != colors.text);
  // The rows' durations at the body's right end, inside where the corner would be.
  CHECK(count(s, colors.text_faint, beside.left, beside.top, layout::code_width, corner_high) > 0);
  // A corner that changes makes such a sink no work: it is not read, so a version 3 code lays
  // nothing out again either.
  // A sink with nothing moving shows it.
  screen still(without_code);
  still.paint();
  REQUIRE(!still.sink.dirty());
  const symbol code6 = code6_of(url6);
  REQUIRE(code6.version() == 3);
  still.show(&code6, "vtr-2.local");
  CHECK(still.corner.dirty());
  CHECK(!still.sink.dirty(&still.corner));
  const std::uint64_t pixels = still.sink.stats().pixels_presented;
  CHECK(!still.paint());
  CHECK_EQ(still.sink.stats().pixels_presented, pixels);
  // Stacked, the zones run to the margin too.
  screen narrow(without_code, 800, 600);
  narrow.paint();
  CHECK(count(narrow, colors.border, 780 - 12, 394, 12, 192) > 0);
}

TEST_CASE("zoned display: scan_code needs a last row of zones that holds the code on a 1280 "
          "by 720 screen") {
  CHECK(with_code.valid());
  // Time's row given a weight of 1 against Web's 30: 16 pixels of body at 1280 by 720.
  constexpr zone_spec squeezed[] = {{"Web", 30}, {"Network", 1}, {.name = "Time", .beside = true}};
  zoned_config low = with_code;
  low.zones = squeezed;
  CHECK(!low.valid());
  low.scan_code = false;
  CHECK(low.valid());
  // The last row that just holds it, and one pixel less: at 1280 by 720 the rows of zones
  // share 503 pixels, Time's body is its row less 38, so Web takes 313 (503 * 33 / 53) and
  // leaves 190, or 314 (503 * 5 / 8) and leaves 189.
  constexpr zone_spec just[] = {{"Web", 33}, {"Network", 20}, {.name = "Time", .beside = true}};
  constexpr zone_spec under[] = {{"Web", 5}, {"Network", 3}, {.name = "Time", .beside = true}};
  zoned_config fits = with_code, short_by_one = with_code;
  fits.zones = just;
  short_by_one.zones = under;
  CHECK(fits.valid());
  CHECK(!short_by_one.valid());
}

namespace {
struct quiet_status {
  void refresh(zoned_sink&, time::instant) noexcept {}
};
void settle(exec::executor& ex) {
  for (int i = 0; i < 1000; ++i) {
    std::size_t n = ex.fire_timers();
    n += ex.run_ready(1);
    if (n == 0 && !ex.has_ready())
      return;
  }
  const bool settled = false;
  CHECK(settled);
}
} // namespace

TEST_CASE("zoned display: the paint task draws a corner given a new code after a frame, before "
          "the status is due") {
  screen s(with_code);
  exec::executor ex{time::clock_ref(s.clock)};
  io::cancel_source stop;
  quiet_status status;
  const symbol first = code_of("http://192.168.100.31");
  const symbol second = code_of("http://10.0.2.15");
  s.show(&first, "vtr.local");
  ex.spawn(paint(s.sink, ex, status, stop.token(), &s.corner), "paint");
  settle(ex);
  CHECK_EQ(s.sink.stats().frames, 1u);
  CHECK_EQ(differing(s, first, beside), 0);
  s.show(&second, "vtr.local"); // while the task waits out the frame
  s.clock.at = s.clock.at + frame_interval;
  settle(ex);
  CHECK(s.clock.at < time::instant{} + zoned_status_period);
  CHECK_EQ(s.sink.stats().frames, 2u);
  CHECK_EQ(differing(s, second, beside), 0);
  stop.request_cancel();
  settle(ex);
}
