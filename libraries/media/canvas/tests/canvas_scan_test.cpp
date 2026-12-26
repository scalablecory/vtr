// The zoned display's scan code (zoned_config::scan_code, zoned_sink::scan_code): the QR
// code drawn in the waterfall's right corner, a module a square of layout::code_module
// pixels, dark on light with its quiet zone, read back from the framebuffer module by
// module; its caption; drawn again only when the code or the caption changes; none without
// the config's corner; the config's least lanes.
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>
#include <vtr/canvas/zoned_layout.hpp>
#include <vtr/canvas/zoned_sink.hpp>
#include <vtr/qr/qr.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::canvas;

namespace {

constexpr lane_spec lanes[] = {
    {.category = log::cat::http.id, .name = "HTTP", .ink = 0x7aaeff, .zone = 0, .served = true},
    {.category = log::cat::tls.id, .name = "TLS", .ink = 0x6fd6a8, .zone = 0},
    {.category = log::cat::dns.id, .name = "DNS", .ink = 0x5fd0d8, .zone = 1},
    {.category = log::cat::dhcp.id, .name = "DHCP", .ink = 0xf5b26b, .zone = 1},
    {.category = log::cat::mdns.id, .name = "mDNS", .ink = 0xf49ac1, .zone = 1},
    {.category = log::cat::ntp.id, .name = "NTP", .ink = 0xb79cff, .zone = 2},
};
constexpr zone_spec zones[] = {{"Web", 9}, {"Network", 6}, {"Time", 3}};
constexpr zoned_config with_code{.lanes = lanes, .zones = zones, .scan_code = true};
constexpr zoned_config without_code{.lanes = lanes, .zones = zones};

constexpr std::int32_t wide = 1280, high = 720; // scale 1

// A 1280 by 720 screen (BGR framebuffer, as QEMU's) and its sink over `config`.
struct screen {
  explicit screen(const zoned_config& config)
      : sink{surface(back, wide, high, wide),
             {front.data(), wide, high, wide, text_grid::bgrx_8888},
             config} {}
  std::vector<std::uint32_t> back = std::vector<std::uint32_t>(std::size_t{wide} * high);
  std::vector<std::byte> front = std::vector<std::byte>(std::size_t{wide} * high * 4);
  zoned_sink sink;

  // The framebuffer's pixel (x, y) as 0xRRGGBB.
  [[nodiscard]] std::uint32_t pixel(std::int32_t x, std::int32_t y) const {
    std::uint32_t v = 0;
    for (int i = 0; i < 3; ++i)
      v |= std::uint32_t{static_cast<std::uint8_t>(
               front[(std::size_t(y) * wide + std::size_t(x)) * 4 + std::size_t(i)])}
           << (8 * i);
    return v;
  }
};

// The code's square at scale 1: its quiet zone's top left, the screen's margin from the
// right, layout::caption_top below the status bar.
constexpr std::int32_t square =
    (scan_symbol::max_size + 2 * layout::code_quiet) * layout::code_module;
constexpr std::int32_t square_left = wide - layout::margin - square;
constexpr std::int32_t square_top = layout::status_height + layout::caption_top;
static_assert(square_left == 1128 && square_top == 54 && square == 132);

// The centre of module (x, y) of the code.
constexpr std::int32_t centre(int at) {
  return (layout::code_quiet + at) * layout::code_module + layout::code_module / 2;
}

// Whether the screen shows `code`'s modules where they go, each dark one in the ground's
// colour and each light one, the quiet zone's too, in the text's: the modules that differ.
int differing(const screen& s, const scan_symbol& code) {
  const zoned_palette colors;
  int wrong = 0;
  for (int y = -layout::code_quiet; y < code.size() + layout::code_quiet; ++y)
    for (int x = -layout::code_quiet; x < code.size() + layout::code_quiet; ++x) {
      const bool inside = x >= 0 && y >= 0 && x < code.size() && y < code.size();
      const std::uint32_t want = inside && code.dark(x, y) ? colors.ground : colors.text;
      wrong += s.pixel(square_left + centre(x), square_top + centre(y)) == want ? 0 : 1;
    }
  return wrong;
}

// Whether a row of pixels under the code, across its square, has the caption's colour.
bool caption_drawn(const screen& s) {
  const zoned_palette colors;
  const std::int32_t top = square_top + square + layout::code_caption_gap;
  for (std::int32_t y = top; y < top + 16; ++y)
    for (std::int32_t x = square_left; x < square_left + square; ++x)
      if (s.pixel(x, y) == colors.text_soft)
        return true;
  return false;
}

scan_symbol code_of(std::string_view url) { return *qr::encode<2>(url, {.min_version = 2}); }

} // namespace

TEST_CASE("zoned display: the scan code is drawn in the waterfall's corner, module for "
          "module, with its quiet zone and its caption") {
  screen s(with_code);
  REQUIRE(s.sink.drawing());
  const scan_symbol code = code_of("http://192.168.100.31");
  s.sink.scan_code(&code, "vtr.local");
  CHECK(s.sink.paint(time::instant{}));
  CHECK_EQ(differing(s, code), 0);
  CHECK(caption_drawn(s));
  // Another address's code, read against this one's, differs: the check reads the screen.
  CHECK(differing(s, code_of("http://10.0.2.15")) > 0);
}

TEST_CASE("zoned display: a scan code asked for again draws nothing, and a new one is drawn "
          "in its place") {
  screen s(with_code);
  const scan_symbol first = code_of("http://192.168.100.31");
  const scan_symbol second = code_of("http://10.0.2.15");
  s.sink.scan_code(&first, "vtr.local");
  s.sink.paint(time::instant{});
  const std::uint64_t pixels = s.sink.stats().pixels_presented;
  s.sink.scan_code(&first, "vtr.local"); // each second, the same
  CHECK(!s.sink.dirty());
  s.sink.scan_code(&second, "vtr.local");
  CHECK(s.sink.dirty());
  CHECK(s.sink.paint(time::instant{}));
  CHECK(s.sink.stats().pixels_presented > pixels);
  CHECK_EQ(differing(s, second), 0);
  // A new caption alone is drawn too, of another length or of the same.
  s.sink.scan_code(&second, "vtr-2.local");
  CHECK(s.sink.dirty());
  s.sink.paint(time::instant{});
  s.sink.scan_code(&second, "vtr-3.local");
  CHECK(s.sink.dirty());
  s.sink.paint(time::instant{});
  // No code, asked for twice: the second draws nothing.
  s.sink.scan_code(nullptr, "vtr-3.local");
  CHECK(s.sink.dirty());
  s.sink.paint(time::instant{});
  s.sink.scan_code(nullptr, "vtr-3.local");
  CHECK(!s.sink.dirty());
}

TEST_CASE("zoned display: without a code the corner is blank but for its caption") {
  screen s(with_code);
  const scan_symbol code = code_of("http://192.168.100.31");
  s.sink.scan_code(&code, "vtr.local");
  s.sink.paint(time::instant{});
  s.sink.scan_code(nullptr, "vtr.local"); // the lease given up
  CHECK(s.sink.paint(time::instant{}));
  const zoned_palette colors;
  CHECK_EQ(s.pixel(square_left + centre(-1), square_top + centre(-1)), colors.ground);
  CHECK(caption_drawn(s));
}

TEST_CASE("zoned display: a config without scan_code draws no code, whatever it is given") {
  screen s(without_code);
  const scan_symbol code = code_of("http://192.168.100.31");
  s.sink.scan_code(&code, "vtr.local");
  s.sink.paint(time::instant{});
  const zoned_palette colors;
  CHECK(s.pixel(square_left + centre(-1), square_top + centre(-1)) != colors.text);
  CHECK(!caption_drawn(s));
}

TEST_CASE("zoned display: scan_code needs the lanes whose height holds the code") {
  CHECK(with_code.valid());
  zoned_config fewer = with_code;
  fewer.lanes = std::span(lanes).first(scan_code_lanes - 1);
  CHECK(!fewer.valid());
  fewer.scan_code = false;
  CHECK(fewer.valid());
  // The waterfall of scan_code_lanes lanes holds the code and its caption above its rule.
  constexpr std::int32_t waterfall =
      layout::caption_top + layout::caption_height + layout::caption_gap +
      static_cast<std::int32_t>(scan_code_lanes) * layout::lane_pitch + layout::waterfall_foot;
  CHECK(layout::caption_top + square + layout::code_caption_gap + layout::caption_height <
        waterfall);
}
