// The zoned display (zoned_sink.hpp): operations into lines (start, progress, done, failed,
// cancelled, an event, a drop warning), pinning a live line at its zone's foot, a zone with
// more live operations than slots, the status bar's counts, the pixels a line's mark draws,
// repainting only what changed (nothing for a still screen), and the paint task's timing.
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/canvas/text.hpp>
#include <vtr/canvas/zoned_layout.hpp>
#include <vtr/canvas/zoned_sink.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::canvas;

namespace {

struct manual_clock {
  time::instant at{};
  time::instant now() const noexcept { return at; }
};

constexpr lane_spec lanes[] = {
    {.category = log::cat::http.id, .name = "HTTP", .ink = 0x7aaeff, .zone = 0, .served = true},
    {.category = log::cat::tls.id, .name = "TLS", .ink = 0x6fd6a8, .zone = 0},
    {.category = log::cat::dns.id, .name = "DNS", .ink = 0x5fd0d8, .zone = 1},
    {.category = log::cat::ntp.id, .name = "NTP", .ink = 0xb79cff, .zone = 2},
    {.category = log::cat::dhcp.id, .name = "DHCP", .ink = 0xf5b26b, .zone = 1},
    {.category = log::cat::mdns.id, .name = "mDNS", .ink = 0xf49ac1, .zone = 1},
};
constexpr zone_spec zones[] = {{"Web", 9}, {"Network", 6}, {"Time", 3}};
constexpr zoned_config config{.lanes = lanes, .zones = zones};

using zoned_logger = log::logger<log::config, log::sinks<zoned_sink&>>;

// A 1024 by 768 screen: the back buffer, the framebuffer (BGR, as QEMU's), the sink and a
// logger writing to it.
struct screen {
  manual_clock clock;
  std::vector<std::uint32_t> back = std::vector<std::uint32_t>(1024 * 768);
  std::vector<std::byte> front = std::vector<std::byte>(1024 * 768 * 4);
  zoned_sink sink{surface(back, 1024, 768, 1024),
                  {front.data(), 1024, 768, 1024, text_grid::bgrx_8888},
                  config};
  zoned_logger lg{time::clock_ref(clock), log::sinks<zoned_sink&>(sink)};

  void drain() { lg.drain_some(256); }
  void at(std::int64_t ms) { clock.at = time::instant{} + time::milliseconds(ms); }
  // Drains, then paints at the clock's instant.
  bool paint() {
    drain();
    return sink.paint(clock.at);
  }
  // The bottom row of zone `zone`.
  zoned_sink::row_view foot(std::size_t zone) const {
    return sink.shown(zone, sink.zone_rows(zone) - 1);
  }
  // The front buffer's pixel (x, y) as 0xRRGGBB.
  std::uint32_t pixel(std::int32_t x, std::int32_t y) const {
    std::uint32_t v = 0;
    for (int i = 0; i < 4; ++i)
      v |= std::uint32_t{static_cast<std::uint8_t>(
               front[(std::size_t(y) * 1024 + std::size_t(x)) * 4 + std::size_t(i)])}
           << (8 * i);
    return v & 0xffffffu;
  }
};

std::string text(std::string_view v) { return std::string(v); }

// The waterfall at scale 1 on the 1024 by 768 screen: the lanes from y 78, the tracks from x
// 74 to 940, the now mark in their last 2 columns.
constexpr std::int32_t lanes_top = 78, track_left = 74, track_right = 940;

// A track: its top and height.
struct track_rows {
  std::int32_t top = 0, height = 0;
};
// Lane `lane`'s track, found as tools/test-runner/screen_text.py's read_waterfall finds it:
// the runs of rows where the now mark's column is not the ground.
track_rows track_of(const screen& s, std::size_t lane) {
  std::vector<track_rows> found;
  std::int32_t start = -1;
  for (std::int32_t y = lanes_top; y <= lanes_top + 24 * 6; ++y) {
    const bool inside =
        y < lanes_top + 24 * 6 && s.pixel(track_right - 1, y) != config.palette.ground;
    if (inside && start < 0) {
      start = y;
    } else if (!inside && start >= 0) {
      found.push_back({start, y - start});
      start = -1;
    }
  }
  return lane < found.size() ? found[lane] : track_rows{};
}

// Lane `lane`'s track as read_waterfall reads it: per sub-row in use (a band of the track's
// inner rows with pixels not of the track's colour), its bars (runs of such pixels), the now
// mark and anything from `stop` on left out.
std::vector<int> bands(const screen& s, std::size_t lane, std::int32_t stop = track_right - 2) {
  const track_rows track = track_of(s, lane);
  std::vector<int> out;
  int band = 0;
  for (std::int32_t y = track.top + 1; y < track.top + track.height - 1; ++y) {
    int runs = 0;
    bool inked = false;
    for (std::int32_t x = track_left + 4; x < stop; ++x) {
      const bool ink = s.pixel(x, y) != config.palette.track;
      runs += ink && !inked ? 1 : 0;
      inked = ink;
    }
    if (runs != 0) {
      band = std::max(band, runs);
    } else if (band != 0) {
      out.push_back(band);
      band = 0;
    }
  }
  if (band != 0)
    out.push_back(band);
  return out;
}

// The rows of lane `lane`'s track at column `x` not of the track's colour: a bar's thickness
// there, or the sum of its sub-rows' bars.
int inked_rows(const screen& s, std::size_t lane, std::int32_t x) {
  const track_rows track = track_of(s, lane);
  int rows = 0;
  for (std::int32_t y = track.top; y < track.top + track.height; ++y)
    rows += s.pixel(x, y) != config.palette.track ? 1 : 0;
  return rows;
}

// The pixels of the text colour in the "+N" badge's place on lane `lane`'s row.
std::size_t badge_ink(const screen& s, std::size_t lane) {
  const track_rows track = track_of(s, lane);
  std::size_t ink = 0;
  for (std::int32_t y = track.top - 3; y < track.top + track.height + 3; ++y)
    for (std::int32_t x = track_right - 8 - 3 * 8; x < track_right - 8; ++x)
      ink += s.pixel(x, y) == config.palette.text ? 1 : 0;
  return ink;
}

// Paints at the clock's instant until the lanes' heights stop moving (each paint moves them
// a step), at most `frames` times.
void settle(screen& s, int frames = 12) {
  for (int i = 0; i < frames; ++i)
    s.paint();
}

} // namespace

TEST_CASE("zoned: the layout gives each zone rows by its weight; a small surface or an "
          "invalid config draws nothing") {
  screen s;
  REQUIRE(s.sink.drawing());
  CHECK_EQ(s.sink.zone_rows(0), 9u);
  CHECK_EQ(s.sink.zone_rows(1), 6u);
  CHECK_EQ(s.sink.zone_rows(2), 2u);
  CHECK_EQ(s.sink.zone_rows(3), 0u);
  std::vector<std::uint32_t> back(639 * 400);
  zoned_sink small(surface(back, 639, 400, 639), {}, config);
  CHECK(!small.drawing());
  const lane_spec stray[] = {{.category = 5, .name = "X", .ink = 1, .zone = 3}};
  CHECK(!(zoned_config{.lanes = stray, .zones = zones}.valid()));
  CHECK(!(zoned_config{.lanes = {}, .zones = zones}.valid()));
  CHECK(!(zoned_config{.lanes = lanes, .zones = {}}.valid()));
  const zone_spec weightless[] = {{"Web", 0}};
  const lane_spec one[] = {{.category = 5, .name = "X", .ink = 1, .zone = 0}};
  CHECK(!(zoned_config{.lanes = one, .zones = weightless}.valid()));
  CHECK(!(zoned_config{.lanes = one, .zones = zones, .window = time::duration{}}.valid()));
  CHECK((zoned_config{.lanes = one, .zones = zones}.valid()));
  std::vector<std::uint32_t> big(1024 * 768);
  zoned_sink refused(surface(big, 1024, 768, 1024), {},
                     zoned_config{.lanes = stray, .zones = zones});
  CHECK(!refused.drawing());
  CHECK(!refused.paint(time::instant{}));
}

TEST_CASE("zoned: operations live at once in one zone, events between them, all count in "
          "flight") {
  // A boot's order: the lease starts, an address and an advertisement are logged, the
  // claim starts while the lease waits.
  screen s;
  auto lease = s.lg.start<log::cat::dhcp, "lease">();
  s.lg.info<log::cat::net, "IPv6 address {a}">(std::string_view("fe80::1"));
  s.lg.info<log::cat::mdns, "vtr.local advertises {a}">(std::string_view("fe80::1"));
  auto claim = s.lg.start<log::cat::mdns, "claim vtr.local">();
  claim.progress<"probe 1 of 3">();
  s.paint();
  CHECK_EQ(s.sink.in_flight(), 2u);
  claim.done<"serving">();
  s.paint();
  CHECK_EQ(s.sink.in_flight(), 1u);
  (void)lease;
}

TEST_CASE("zoned: an operation's line goes live at its zone's foot, takes its progress, and "
          "ends with its result") {
  screen s;
  s.at(1204);
  auto get = s.lg.start<log::cat::http, "GET {path}">(std::string_view("/now"));
  s.paint();
  zoned_sink::row_view row = s.foot(0);
  CHECK_EQ(row.id, get.id().value);
  CHECK(row.state == line_state::live);
  CHECK_EQ(text(row.label), "GET /now");
  CHECK_EQ(text(row.category), "HTTP");
  CHECK_EQ(text(row.start), "+1.204");
  CHECK_EQ(text(row.text), "");
  CHECK_EQ(s.sink.in_flight(), 1u);
  CHECK(s.sink.moving());
  get.progress<"fetching {host}">(std::string_view("upstream.test"));
  s.paint();
  CHECK_EQ(text(s.foot(0).text), "fetching upstream.test");
  s.at(1247);
  get.done<"{code}">(std::uint16_t{200});
  s.paint();
  row = s.foot(0);
  CHECK(row.state == line_state::done);
  CHECK_EQ(text(row.text), "200");
  CHECK_EQ(s.sink.in_flight(), 0u);
  CHECK_EQ(s.sink.served(), 1u);
  // Lines of other zones' lanes go to theirs.
  auto lookup = s.lg.start<log::cat::dns, "A {name}">(std::string_view("up.test"));
  s.paint();
  CHECK_EQ(text(s.foot(1).label), "A up.test");
  CHECK_EQ(s.foot(0).id, get.id().value);
  lookup.done<"1 answer">();
}

TEST_CASE("zoned: an operation's status is its line's state, as a progress is") {
  screen s;
  auto connection = s.lg.start<log::cat::dns, "HTTP client {peer}">(std::string_view("10.0.0.4"));
  connection.status<"{version} · {n} requests">(std::string_view("HTTP/1.1"), 3u);
  s.paint();
  CHECK(s.foot(1).state == line_state::live);
  CHECK_EQ(text(s.foot(1).text), "HTTP/1.1 · 3 requests");
  connection.done<"closed">();
}

TEST_CASE("zoned: a progress after an operation's end adds to what the end said, past a comma, "
          "and the line stays ended") {
  screen s;
  auto get = s.lg.start<log::cat::http, "GET /">();
  s.paint();
  get.done<"GET / {code}">(std::uint16_t{200});
  const log::op_parts parts{.id = get.id().value, .parent = 0, .started = time::instant{}};
  auto later = s.lg.resume<log::level::info, log::cat::http>(parts);
  later.progress<"acked at {t}">(time::milliseconds(82));
  (void)later.release();
  s.paint();
  CHECK(s.foot(0).state == line_state::done);
  CHECK_EQ(text(s.foot(0).text), "200, acked at 82.000 ms");
  CHECK_EQ(s.sink.stats().orphans, 0u);
  // One whose state is long already keeps what fits, then an ellipsis.
  auto put = s.lg.start<log::cat::http, "PUT /">();
  put.done<"{why}">(std::string_view("a state of forty-four bytes, near the room"));
  auto again = s.lg.resume<log::level::info, log::cat::http>(
      log::op_parts{.id = put.id().value, .parent = 0, .started = time::instant{}});
  again.progress<"acked at {t}">(time::milliseconds(82));
  (void)again.release();
  s.paint();
  const std::string shown = text(s.foot(0).text);
  CHECK(shown.starts_with("a state of forty-four bytes, near the room, a"));
  CHECK(shown.ends_with("\xe2\x80\xa6"));
}

TEST_CASE("zoned: an end that repeats its start's text shows only what it adds; one that "
          "starts otherwise shows whole") {
  screen s;
  // A request line as the host logs it: the end repeats the start, then gives the status,
  // past what one state's bytes would hold of the whole.
  constexpr std::string_view peer = "fd00:76:74:0:724b:d990:5787:5b0c";
  auto get = s.lg.start<log::cat::http, "{peer} GET /items/2 HTTP/1.1">(peer);
  auto put = s.lg.start<log::cat::http, "{peer} PUT /x HTTP/1.1">(peer);
  s.paint();
  get.done<"{peer} GET /items/2 HTTP/1.1 {code}">(peer, std::uint16_t{200});
  put.done<"{peer} PUT /y HTTP/1.1 {code}">(peer, std::uint16_t{404}); // not its start: whole
  s.paint();
  const zoned_sink::row_view first = s.sink.shown(0, s.sink.zone_rows(0) - 2);
  REQUIRE(first.id == get.id().value);
  CHECK(text(first.label).size() + 4 > state_bytes);
  CHECK_EQ(text(first.text), "200");
  const zoned_sink::row_view second = s.foot(0);
  REQUIRE(second.id == put.id().value);
  const std::string whole = std::string(peer) + " PUT /y HTTP/1.1 404";
  REQUIRE(whole.size() > state_bytes);
  CHECK_EQ(text(second.text), whole.substr(0, state_bytes - 3) + "\xe2\x80\xa6");
}

TEST_CASE("zoned: an end that repeats its start's text and a colon shows what follows it") {
  screen s;
  auto lookup = s.lg.start<log::cat::http, "A {name}">(std::string_view("pool.ntp.org"));
  s.paint();
  lookup.done<"A {name}: {answer}">(std::string_view("pool.ntp.org"),
                                    std::string_view("no records of the type"));
  s.paint();
  const zoned_sink::row_view shown = s.foot(0);
  REQUIRE(shown.id == lookup.id().value);
  CHECK_EQ(text(shown.text), "no records of the type");
}

TEST_CASE("zoned: a label past its bytes ends in an ellipsis, cut before a character it "
          "would split, and its end still shows only what it adds") {
  screen s;
  // 60 bytes, then a two-byte character over the cut, then more (a literal: the log cuts a
  // long string field itself).
  constexpr std::string_view long_label =
      "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\xc3\xa9"
      "bbbbbbbbbbbbbbbbbbbb";
  static_assert(long_label.size() > label_bytes);
  auto op = s.lg.start<log::cat::ntp,
                       "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\xc3\xa9"
                       "bbbbbbbbbbbbbbbbbbbb">();
  s.paint();
  CHECK_EQ(text(s.foot(2).label), std::string(60, 'a') + "\xe2\x80\xa6");
  // A short label is kept whole.
  auto short_op = s.lg.start<log::cat::ntp, "{label}">(std::string_view("short"));
  s.paint();
  CHECK_EQ(text(s.foot(2).label), "short");
  op.done<"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\xc3\xa9"
          "bbbbbbbbbbbbbbbbbbbb 200">();
  short_op.done<"ok">();
  s.paint();
  const zoned_sink::row_view ended = s.sink.shown(2, s.sink.zone_rows(2) - 2);
  REQUIRE(ended.id == op.id().value);
  CHECK_EQ(text(ended.text), std::string(long_label.substr(60)) + " 200");
}

TEST_CASE("zoned: an operation of no duration draws a bar of the least width in the "
          "waterfall") {
  screen s;
  auto op = s.lg.start<log::cat::http, "GET /">();
  op.done<"200">();
  s.at(2000); // the bar in the window's middle
  s.paint();
  REQUIRE(s.sink.scale() == 1);
  // The HTTP lane's track, through its middle: from its first pixel of the track's colour
  // to its last, the pixels of another colour are the bar's.
  const std::int32_t y = 78 + 3 + 7;
  std::int32_t first = -1, last = -1;
  for (std::int32_t x = 0; x < 1024; ++x)
    if (s.pixel(x, y) == config.palette.track) {
      first = first < 0 ? x : first;
      last = x;
    }
  REQUIRE(first >= 0);
  std::int32_t bar = 0;
  for (std::int32_t x = first; x <= last; ++x)
    bar += s.pixel(x, y) == config.palette.track ? 0 : 1;
  CHECK(bar >= bar_min_width);
  CHECK(bar <= bar_min_width + 2);
}

TEST_CASE("zoned: a bar that ends at the window's right edge moves left to show whole") {
  screen s;
  s.at(1000);
  auto op = s.lg.start<log::cat::http, "GET /">();
  op.done<"200">();
  s.paint(); // ended now: at the track's right end
  REQUIRE(s.sink.scale() == 1);
  const std::int32_t y = 78 + 3 + 7;
  std::int32_t last = -1;
  for (std::int32_t x = 0; x < 1024; ++x)
    if (s.pixel(x, y) == config.palette.track)
      last = x;
  REQUIRE(last >= 0);
  // After the track's last pixel of its own colour: the bar, under the now mark at its
  // right, then the row's ground.
  std::int32_t shown = 0;
  for (std::int32_t x = last + 1; x < 1024 && s.pixel(x, y) != config.palette.ground; ++x)
    ++shown;
  CHECK(shown >= bar_min_width);
  CHECK(shown <= bar_min_width + 2);
}

// The pixels of a bar on the HTTP lane's middle row at scale 1: from the track's last
// pixel of its own colour on, up to the row's ground.
std::vector<std::uint32_t> bar_at_right(const screen& s) {
  const std::int32_t y = 78 + 3 + 7;
  std::int32_t last = -1;
  for (std::int32_t x = 0; x < 1024; ++x)
    if (s.pixel(x, y) == config.palette.track)
      last = x;
  std::vector<std::uint32_t> out;
  for (std::int32_t x = last + 1; last >= 0 && x < 1024 && s.pixel(x, y) != config.palette.ground;
       ++x)
    out.push_back(s.pixel(x, y));
  return out;
}

// How far `v`'s green channel is from the track's, in eighths of the way to `ink`'s.
int eighths_toward(std::uint32_t v, std::uint32_t ink) {
  const int track = int(config.palette.track >> 8 & 0xff);
  return (int(v >> 8 & 0xff) - track) * 8 / (int(ink >> 8 & 0xff) - track);
}

TEST_CASE("zoned: a live bar has a bright head at its growing end; an ended bar has none and "
          "is faint") {
  screen s;
  auto op = s.lg.start<log::cat::http, "GET /">();
  s.at(300);
  s.paint();
  REQUIRE(s.sink.scale() == 1);
  const std::vector<std::uint32_t> live = bar_at_right(s);
  REQUIRE(live.size() >= 4);
  CHECK(std::count(live.begin(), live.end(), config.palette.text) >= 1);
  op.done<"200">();
  s.at(301);
  s.paint();
  const std::vector<std::uint32_t> ended = bar_at_right(s);
  REQUIRE(ended.size() >= 4);
  CHECK(std::count(ended.begin(), ended.end(), config.palette.text) == 0);
  // The ended bar's body, short of the now mark: well short of the lane's ink.
  const int toward = eighths_toward(ended[1], lanes[0].ink);
  CHECK(toward >= 1);
  CHECK(toward <= 3);
}

TEST_CASE("zoned: operations of one lane in flight together stack in sub-rows, a bar each") {
  screen s;
  auto first = s.lg.start<log::cat::http, "GET /a">();
  s.at(500);
  s.paint();
  CHECK_EQ(bands(s, 0), std::vector<int>{1});
  auto second = s.lg.start<log::cat::http, "GET /b">();
  s.at(1000);
  s.paint();
  CHECK_EQ(bands(s, 0), (std::vector<int>{1, 1}));
  auto third = s.lg.start<log::cat::http, "GET /c">();
  s.at(1500);
  s.paint();
  CHECK_EQ(bands(s, 0), (std::vector<int>{1, 1, 1}));
  // The others' lanes are untouched.
  CHECK(bands(s, 1).empty());
  first.done<"200">();
  second.done<"200">();
  third.done<"200">();
}

TEST_CASE("zoned: a finished bar's sub-row is free again once a new bar clears its least "
          "width") {
  screen s;
  auto quick = s.lg.start<log::cat::http, "GET /a">();
  quick.done<"200">();
  s.at(1); // within the first bar's least width: the next sub-row
  auto close = s.lg.start<log::cat::http, "GET /b">();
  close.done<"200">();
  s.at(1000); // long after: the first sub-row again, beside the first bar
  auto later = s.lg.start<log::cat::http, "GET /c">();
  later.done<"200">();
  s.at(1500);
  s.paint();
  CHECK_EQ(bands(s, 0), (std::vector<int>{2, 1}));
}

TEST_CASE("zoned: a lane past its sub-rows counts the bars with no sub-row in a badge") {
  screen s;
  std::vector<decltype(s.lg.start<log::cat::http, "GET /many">())> open;
  for (int i = 0; i < lane_slots + 2; ++i)
    open.push_back(s.lg.start<log::cat::http, "GET /many">());
  s.at(500);
  settle(s);
  // The badge's text ends a glyph before the track's end: up to three glyphs before it.
  const std::int32_t badge = track_right - 8 - 3 * 8;
  CHECK_EQ(bands(s, 0, badge - 2), (std::vector<int>{1, 1, 1}));
  CHECK(badge_ink(s, 0) >= 10);
  for (auto& op : open)
    op.done<"200">();
  // A lane within its sub-rows has no badge there.
  screen within;
  auto one = within.lg.start<log::cat::http, "GET /one">();
  within.at(500);
  settle(within);
  CHECK_EQ(badge_ink(within, 0), 0u);
  one.done<"200">();
}

// The tracks' heights as the lanes' pitches give them (zoned_draw.cpp's lane_pitch_for, less
// the track's 10 pixels of margin): idle, one sub-row, two, three.
constexpr std::int32_t idle_track = 8, one_track = 14, two_track = 23, three_track = 34;

TEST_CASE("zoned: a lane grows with its overlapping bars, each 10 pixels thick, while idle "
          "lanes shrink to their names' rows within the waterfall's height") {
  for (const int count : {1, 2, 3, 8}) {
    screen s;
    std::vector<decltype(s.lg.start<log::cat::http, "GET /a">())> open;
    for (int i = 0; i < count; ++i)
      open.push_back(s.lg.start<log::cat::http, "GET /a">());
    s.at(500);
    settle(s);
    const int rows = count < lane_slots ? count : lane_slots;
    const std::int32_t heights[] = {one_track, two_track, three_track};
    CHECK_EQ(track_of(s, 0).height, heights[rows - 1]);
    CHECK_EQ(bands(s, 0, track_right - 8 - 3 * 8 - 2), std::vector<int>(std::size_t(rows), 1));
    // Through the bars (they start at 0, seven eighths into the window): 10 rows of ink each,
    // a lone live bar's glow over the whole track.
    CHECK_EQ(inked_rows(s, 0, 860), rows == 1 ? one_track : 10 * rows);
    CHECK_EQ(badge_ink(s, 0) != 0, count > lane_slots);
    // The idle lanes: a thin track each, every lane's track and its 10 pixels of margin
    // inside the height the lanes had before.
    std::int32_t pitches = 0;
    for (std::size_t lane = 0; lane < std::size(lanes); ++lane) {
      if (lane != 0)
        CHECK_EQ(track_of(s, lane).height, idle_track);
      pitches += track_of(s, lane).height + 10;
    }
    CHECK(pitches <= 24 * static_cast<std::int32_t>(std::size(lanes)));
    for (auto& op : open)
      op.done<"200">();
  }
}

TEST_CASE("zoned: with every lane busy the lanes keep their usual height, a sub-row each, and "
          "count the rest in their badges") {
  screen s;
  std::vector<log::op_parts> open;
  for (int i = 0; i < lane_slots; ++i) {
    open.push_back(s.lg.start<log::cat::http, "a">().release());
    open.push_back(s.lg.start<log::cat::tls, "a">().release());
    open.push_back(s.lg.start<log::cat::dns, "a">().release());
    open.push_back(s.lg.start<log::cat::ntp, "a">().release());
    open.push_back(s.lg.start<log::cat::dhcp, "a">().release());
    open.push_back(s.lg.start<log::cat::mdns, "a">().release());
  }
  s.at(500);
  settle(s);
  for (std::size_t lane = 0; lane < std::size(lanes); ++lane) {
    CHECK_EQ(track_of(s, lane).height, one_track);
    CHECK_EQ(track_of(s, lane).top, lanes_top + 3 + 24 * static_cast<std::int32_t>(lane));
    CHECK(badge_ink(s, lane) >= 10);
  }
}

// Starts an operation in every lane but HTTP, `per_lane` each, so that every lane is busy
// and each keeps one drawn sub-row.
void busy_other_lanes(screen& s, std::vector<log::op_parts>& open, int per_lane) {
  for (int i = 0; i < per_lane; ++i) {
    open.push_back(s.lg.start<log::cat::tls, "a">().release());
    open.push_back(s.lg.start<log::cat::dns, "a">().release());
    open.push_back(s.lg.start<log::cat::ntp, "a">().release());
    open.push_back(s.lg.start<log::cat::dhcp, "a">().release());
    open.push_back(s.lg.start<log::cat::mdns, "a">().release());
  }
}

// The pixels of the text colour that `text` draws at scale 1, as the badge draws it.
std::size_t text_ink(std::string_view text) {
  std::vector<std::uint32_t> pixels(64 * 16);
  surface on(pixels, 64, 16, 64);
  draw_text(on, 0, 0, text, config.palette.text);
  return static_cast<std::size_t>(std::count(pixels.begin(), pixels.end(), config.palette.text));
}

// The pixels of the lane's ink at full strength (a live bar's) in lane `lane`'s track, the
// badge's place left out.
std::size_t full_ink(const screen& s, std::size_t lane) {
  const track_rows track = track_of(s, lane);
  std::size_t full = 0;
  for (std::int32_t y = track.top; y < track.top + track.height; ++y)
    for (std::int32_t x = track_left + 4; x < track_right - 8 - 4 * 8; ++x)
      full += s.pixel(x, y) == lanes[lane].ink ? 1 : 0;
  return full;
}

TEST_CASE("zoned: a live bar past a lane's drawn sub-rows takes the row of an ended one") {
  screen s;
  // Every lane busy: each keeps one sub-row. The HTTP lane's three operations hold sub-rows
  // 0, 1 and 2; the one in sub-row 0, the first to start, ends, so the two live ones, started
  // after it, have no drawn row of their own.
  std::vector<log::op_parts> open;
  auto first = s.lg.start<log::cat::http, "a">();
  s.at(300);
  open.push_back(s.lg.start<log::cat::http, "a">().release());
  open.push_back(s.lg.start<log::cat::http, "a">().release());
  busy_other_lanes(s, open, lane_slots);
  s.at(500);
  first.done<"200">();
  s.at(1000);
  settle(s);
  const track_rows track = track_of(s, 0);
  REQUIRE(track.height == one_track);
  // A live bar is the lane's ink at full strength; an ended one is fainter.
  CHECK(full_ink(s, 0) >= 100);
  // Where only the ended bar was (from 0 to 300 ms: x 723 to 788 at 1000 ms), the track:
  // the ended bar gave its row up.
  std::size_t ended = 0;
  for (std::int32_t x = 726; x < 786; ++x)
    ended += s.pixel(x, track.top + track.height / 2) == config.palette.track ? 0 : 1;
  CHECK_EQ(ended, 0u);
  // The ended bar and the second live one are counted in the badge.
  CHECK_EQ(badge_ink(s, 0), text_ink("+2"));
}

TEST_CASE("zoned: a live bar past a lane's drawn sub-rows takes no row a live bar holds") {
  screen s;
  // The HTTP lane's sub-row 0 holds a live operation, sub-row 1 one that ends, sub-row 2
  // one still live: with one sub-row drawn, the last has none to take.
  std::vector<log::op_parts> open;
  open.push_back(s.lg.start<log::cat::http, "a">().release());
  auto second = s.lg.start<log::cat::http, "a">();
  s.at(300);
  open.push_back(s.lg.start<log::cat::http, "a">().release());
  busy_other_lanes(s, open, lane_slots);
  s.at(500);
  second.done<"200">();
  s.at(1000);
  settle(s);
  REQUIRE(track_of(s, 0).height == one_track);
  CHECK(full_ink(s, 0) >= 100);
  CHECK_EQ(badge_ink(s, 0), text_ink("+2"));
  REQUIRE(text_ink("+2") != text_ink("+1"));
}

TEST_CASE("zoned: a lane's height moves toward its target a step each frame") {
  screen s;
  std::vector<decltype(s.lg.start<log::cat::http, "GET /a">())> open;
  for (int i = 0; i < lane_slots; ++i)
    open.push_back(s.lg.start<log::cat::http, "GET /a">());
  s.at(500);
  s.paint();
  // From idle, where every lane starts.
  CHECK_EQ(track_of(s, 0).height, idle_track + 3);
  CHECK(s.sink.moving());
  s.paint();
  CHECK_EQ(track_of(s, 0).height, idle_track + 6);
  settle(s);
  CHECK_EQ(track_of(s, 0).height, three_track);
  for (auto& op : open)
    op.done<"200">();
  // Once the bars leave the window the lane goes back down, and the screen goes still.
  s.at(500 + 4100);
  settle(s, 20);
  CHECK_EQ(track_of(s, 0).height, idle_track);
  CHECK(!s.sink.moving());
}

TEST_CASE("zoned: while lanes move they stay within the waterfall's height") {
  screen s;
  std::vector<decltype(s.lg.start<log::cat::http, "GET /a">())> open;
  for (int i = 0; i < lane_slots; ++i)
    open.push_back(s.lg.start<log::cat::http, "GET /a">());
  s.at(500);
  settle(s);
  REQUIRE(track_of(s, 0).height == three_track);
  for (auto& op : open)
    op.done<"200">();
  // The tall lane's bars leave the window as every lane gets one: the targets fill the
  // height exactly, so the five growing lanes may take only what the shrinking one gave.
  s.at(500 + 4100);
  std::vector<log::op_parts> busy;
  busy.push_back(s.lg.start<log::cat::http, "a">().release());
  busy.push_back(s.lg.start<log::cat::tls, "a">().release());
  busy.push_back(s.lg.start<log::cat::dns, "a">().release());
  busy.push_back(s.lg.start<log::cat::ntp, "a">().release());
  busy.push_back(s.lg.start<log::cat::dhcp, "a">().release());
  busy.push_back(s.lg.start<log::cat::mdns, "a">().release());
  for (int frame = 0; frame < 8; ++frame) {
    s.paint();
    std::int32_t pitches = 0;
    for (std::size_t lane = 0; lane < std::size(lanes); ++lane)
      pitches += track_of(s, lane).height + 10;
    CHECK(pitches <= 24 * static_cast<std::int32_t>(std::size(lanes)));
  }
  CHECK_EQ(track_of(s, 0).height, one_track);
}

TEST_CASE("zoned: a one-shot event is a tick across its lane's track and takes no sub-row") {
  screen s;
  s.lg.info<log::cat::http, "event">();
  s.at(1000);
  auto op = s.lg.start<log::cat::http, "GET /a">();
  s.lg.info<log::cat::dns, "event">();
  s.at(2000);
  settle(s);
  // The operation took the first sub-row: the lane did not grow for the event.
  CHECK_EQ(track_of(s, 0).height, one_track);
  CHECK_EQ(bands(s, 0), std::vector<int>{2});
  // The tick, a quarter of the window before the bar: the track's whole height inked at the
  // event's time, the window's middle.
  const auto tick_at = [&](std::size_t lane, std::int32_t x) {
    int most = 0;
    for (std::int32_t at = x - 4; at <= x + 4; ++at)
      most = std::max(most, inked_rows(s, lane, at));
    return most;
  };
  const std::int32_t span = track_right - track_left;
  CHECK_EQ(tick_at(0, track_left + span / 2), one_track);
  // An event alone leaves its lane idle, its tick still drawn.
  CHECK_EQ(track_of(s, 2).height, idle_track);
  CHECK_EQ(tick_at(2, track_left + span * 3 / 4), idle_track);
  op.done<"200">();
}

TEST_CASE("zoned: zones beside one another split their row's width and share its height") {
  constexpr zone_spec side[] = {{"Web", 9}, {"Network", 9}, {.name = "Time", .beside = true}};
  std::vector<std::uint32_t> back(1280 * 800);
  zoned_sink split(surface(back, 1280, 800, 1280), {}, zoned_config{.lanes = lanes, .zones = side});
  REQUIRE(split.drawing());
  // Two rows of zones, not three: the zones beside each other have the second row's height
  // each, as many rows as the Web zone of the same weight.
  CHECK_EQ(split.zone_rows(0), 10u);
  CHECK_EQ(split.zone_rows(1), 10u);
  CHECK_EQ(split.zone_rows(2), 10u);
  // Narrower than beside_min_width, half a row would leave a label a few glyphs: the second
  // row's zones split its height instead, each at the full width.
  zoned_sink stacked(surface(back, 1024, 768, 1024), {},
                     zoned_config{.lanes = lanes, .zones = side});
  REQUIRE(stacked.drawing());
  CHECK_EQ(stacked.zone_rows(0), 10u);
  CHECK_EQ(stacked.zone_rows(1), 3u);
  CHECK_EQ(stacked.zone_rows(2), 3u);
  // The same three zones but the first beside none: refused (the lanes' zones all exist).
  constexpr zone_spec first_beside[] = {
      {.name = "Web", .weight = 9, .beside = true}, {"Network", 9}, {"Time", 3}};
  CHECK((zoned_config{.lanes = lanes, .zones = side}.valid()));
  CHECK(!(zoned_config{.lanes = lanes, .zones = first_beside}.valid()));
}

TEST_CASE("zoned: a failed operation is a cross, a cancelled one a dash, and only a done "
          "one of a served lane counts as served") {
  screen s;
  {
    auto a = s.lg.start<log::cat::http, "GET /a">();
    auto b = s.lg.start<log::cat::http, "GET /b">();
    auto c = s.lg.start<log::cat::tls, "handshake">();
    a.failed<"upstream timed out">();
    c.done<"TLS 1.3">();
    (void)b; // ends cancelled when it goes
  }
  s.paint();
  const std::uint32_t rows = s.sink.zone_rows(0);
  CHECK(s.sink.shown(0, rows - 3).state == line_state::failed);
  CHECK_EQ(text(s.sink.shown(0, rows - 3).text), "upstream timed out");
  CHECK(s.sink.shown(0, rows - 2).state == line_state::cancelled);
  CHECK(s.sink.shown(0, rows - 1).state == line_state::done);
  CHECK_EQ(s.sink.served(), 0u); // TLS is not a served lane, and /a failed
  CHECK_EQ(s.sink.in_flight(), 0u);
}

TEST_CASE("zoned: an event of a lane's category is a line of its own; records of other "
          "categories are not drawn") {
  screen s;
  s.lg.info<log::cat::mdns, "answer {name}">(std::string_view("vtr.local"));
  s.lg.info<log::cat::app, "started">();
  s.paint();
  CHECK(s.foot(1).state == line_state::event);
  CHECK_EQ(text(s.foot(1).label), "answer vtr.local");
  CHECK_EQ(s.foot(0).id, 0u);
  CHECK(s.foot(0).label.empty());
  CHECK_EQ(s.sink.in_flight(), 0u);
  CHECK(s.sink.moving()); // its tick in the waterfall moves until it leaves
}

TEST_CASE("zoned: a live line older than the zone's newest is pinned at its foot until it "
          "ends") {
  screen s;
  auto stream = s.lg.start<log::cat::http, "GET /log (event stream)">();
  for (int i = 0; i < 12; ++i) {
    auto page = s.lg.start<log::cat::http, "GET /{i}">(i);
    page.done<"200">();
  }
  s.paint();
  const std::uint32_t rows = s.sink.zone_rows(0);
  const zoned_sink::row_view foot = s.foot(0);
  CHECK_EQ(foot.id, stream.id().value);
  CHECK(foot.pinned);
  CHECK(foot.state == line_state::live);
  // Above it the newest lines, oldest first: /4 to /11.
  CHECK_EQ(text(s.sink.shown(0, rows - 2).label), "GET /11");
  CHECK_EQ(text(s.sink.shown(0, 0).label), "GET /4");
  CHECK(!s.sink.shown(0, 0).pinned);
  stream.done<"closed by peer">();
  s.paint();
  CHECK_EQ(text(s.foot(0).label), "GET /11"); // ended, it scrolls away with the rest
  for (std::uint32_t row = 0; row < rows; ++row)
    CHECK(!s.sink.shown(0, row).pinned);
}

TEST_CASE("zoned: live lines past a zone's rows are pinned but for its newest row") {
  screen s;
  // The Time zone has two rows: three live queries, then a done one.
  auto q1 = s.lg.start<log::cat::ntp, "query 1">();
  auto q2 = s.lg.start<log::cat::ntp, "query 2">();
  auto q3 = s.lg.start<log::cat::ntp, "query 3">();
  auto q4 = s.lg.start<log::cat::ntp, "query 4">();
  q4.done<"offset 1 ms">();
  s.paint();
  REQUIRE(s.sink.zone_rows(2) == 2u);
  CHECK_EQ(text(s.sink.shown(2, 0).label), "query 4"); // the newest keeps its row
  CHECK(!s.sink.shown(2, 0).pinned);
  CHECK_EQ(text(s.sink.shown(2, 1).label), "query 1"); // the oldest live one pinned
  CHECK(s.sink.shown(2, 1).pinned);
  CHECK_EQ(s.sink.in_flight(), 3u);
  q1.done<"ok">();
  q2.done<"ok">();
  q3.done<"ok">();
}

TEST_CASE("zoned: a zone with every slot live counts the next operations in flight without a "
          "line, and their ends bring the count back") {
  screen s;
  std::vector<decltype(s.lg.start<log::cat::dhcp, "op {i}">(0))> ops;
  for (int i = 0; i < 40; ++i)
    ops.push_back(s.lg.start<log::cat::dhcp, "op {i}">(i));
  s.drain();
  CHECK_EQ(s.sink.in_flight(), 40u);
  CHECK_EQ(s.sink.stats().untracked, 8u);
  for (auto& op : ops)
    op.done<"ack">();
  s.drain();
  CHECK_EQ(s.sink.in_flight(), 0u);
  CHECK_EQ(s.sink.stats().orphans, 0u);
}

TEST_CASE("zoned: a ring's drop warning makes open lines unknown; an end that still comes ends "
          "them") {
  screen s;
  auto open = s.lg.start<log::cat::http, "GET /slow">();
  auto ended = s.lg.start<log::cat::http, "GET /fast">();
  ended.done<"200">();
  s.drain();
  s.lg.refuse(3); // three records lost on this core: the drain reports them
  s.lg.info<log::cat::app, "after">();
  s.paint();
  const std::uint32_t rows = s.sink.zone_rows(0);
  CHECK(s.sink.shown(0, rows - 2).state == line_state::unknown);
  CHECK_EQ(text(s.sink.shown(0, rows - 2).text), "unknown: records were lost");
  CHECK(s.sink.shown(0, rows - 1).state == line_state::done);
  CHECK_EQ(s.sink.in_flight(), 0u);
  open.done<"200">();
  s.paint();
  CHECK(s.sink.shown(0, rows - 2).state == line_state::done);
  CHECK_EQ(s.sink.served(), 2u);
}

TEST_CASE("zoned: a line's mark draws the check, the cross and the ring in their colours") {
  screen s;
  auto ok = s.lg.start<log::cat::http, "GET /ok">();
  auto bad = s.lg.start<log::cat::http, "GET /bad">();
  auto live = s.lg.start<log::cat::http, "GET /live">();
  ok.done<"200">();
  bad.failed<"502">();
  s.paint();
  // Count each colour's pixels in the framebuffer: the marks are the only ones drawn in
  // success and danger, and the live ring's arc in the lane's colour beside its text.
  std::size_t success = 0, danger = 0;
  for (std::int32_t y = 0; y < 768; ++y)
    for (std::int32_t x = 0; x < 1024; ++x) {
      success += s.pixel(x, y) == config.palette.success ? 1 : 0;
      danger += s.pixel(x, y) == config.palette.danger ? 1 : 0;
    }
  CHECK(success >= 8);
  CHECK(danger >= 8);
  // The back buffer reached the framebuffer whole.
  bool same = true;
  for (std::size_t i = 0; i < s.back.size(); i += 97)
    same = same && s.pixel(static_cast<std::int32_t>(i % 1024),
                           static_cast<std::int32_t>(i / 1024)) == s.back[i];
  CHECK(same);
  live.done<"200">();
}

TEST_CASE("zoned: a still screen paints nothing, a live line repaints its row, and the "
          "waterfall stops once its bars leave the window") {
  screen s;
  CHECK(s.paint()); // the first frame
  CHECK(!s.sink.dirty());
  CHECK(!s.paint());
  CHECK_EQ(s.sink.stats().still, 1u);
  auto op = s.lg.start<log::cat::http, "GET /">();
  s.paint();
  const std::uint64_t rows = s.sink.stats().rows_drawn;
  const std::uint64_t pixels = s.sink.stats().pixels_presented;
  s.at(50); // the ring turns and the duration ticks: its row alone, and the waterfall
  CHECK(s.paint());
  CHECK_EQ(s.sink.stats().rows_drawn, rows + 1);
  CHECK(s.sink.stats().pixels_presented - pixels < 1024u * 300u);
  op.done<"200">();
  s.at(60);
  s.paint();
  CHECK(s.sink.dirty()); // its bar is in the window
  s.at(4100);
  CHECK(s.paint()); // the bar leaves: its lane shrinks back to idle in two frames
  CHECK(s.sink.dirty());
  CHECK(s.paint());
  CHECK(!s.sink.dirty());
  const std::uint64_t still = s.sink.stats().still;
  CHECK(!s.paint());
  CHECK_EQ(s.sink.stats().still, still + 1);
}

TEST_CASE("zoned: a frame reaches the screen in one pass once it is drawn whole, the rows it "
          "redrew side by side copied as one rectangle") {
  screen s;
  auto a = s.lg.start<log::cat::http, "GET /a">();
  auto b = s.lg.start<log::cat::http, "GET /b">();
  s.paint();
  const zoned_stats before = s.sink.stats();
  s.at(50); // both live rows tick, side by side in their zone, and the waterfall moves
  CHECK(s.paint());
  const zoned_stats after = s.sink.stats();
  CHECK_EQ(after.rows_drawn, before.rows_drawn + 2);
  // The waterfall, then the two rows as one: copied after everything was drawn, so a read
  // of the screen meanwhile sees the whole last frame.
  CHECK_EQ(after.copies, before.copies + 2);
  CHECK(after.pixels_presented > before.pixels_presented);
  a.done<"200">();
  b.done<"200">();
}

TEST_CASE("zoned: the status bar shows the host's text and the counts") {
  screen s;
  s.sink.status("vtr.local 192.168.100.20");
  auto a = s.lg.start<log::cat::http, "GET /">();
  s.paint();
  const std::uint64_t before = s.sink.stats().pixels_presented;
  s.sink.status("vtr.local 192.168.100.20"); // the same text: nothing to redraw
  s.at(1);
  a.done<"200">();
  s.paint();
  CHECK(s.sink.stats().pixels_presented > before);
  CHECK_EQ(s.sink.served(), 1u);
  CHECK(s.sink.status_columns() >= 60u);
}

namespace {
// The status bar's pixels of colour `ink` in its right part (the counts').
std::size_t status_ink(const screen& s, std::uint32_t ink) {
  std::size_t n = 0;
  for (std::int32_t y = 0; y < layout::status_height - 1; ++y)
    for (std::int32_t x = 1024 - layout::margin - layout::status_counts; x < 1024; ++x)
      n += s.pixel(x, y) == ink ? 1 : 0;
  return n;
}
} // namespace

TEST_CASE("zoned: the status bar shows the busy share beside the counts once the host gives "
          "one, at most 100%") {
  screen s;
  s.sink.status("host");
  s.paint();
  const std::size_t bright = status_ink(s, config.palette.text);
  const std::size_t faint = status_ink(s, config.palette.text_faint);
  CHECK_EQ(bright, text_ink("0") + text_ink("0")); // "0 in flight   0 served"
  s.sink.busy(37);
  s.paint();
  CHECK_EQ(status_ink(s, config.palette.text), bright + text_ink("37"));
  std::vector<std::uint32_t> pixels(128 * 16);
  surface on(pixels, 128, 16, 128);
  draw_text(on, 0, 0, "% busy   ", config.palette.text_faint);
  const auto share =
      static_cast<std::size_t>(std::count(pixels.begin(), pixels.end(), config.palette.text_faint));
  CHECK(share > 0);
  CHECK_EQ(status_ink(s, config.palette.text_faint), faint + share);
  s.sink.busy(250);
  s.paint();
  CHECK_EQ(status_ink(s, config.palette.text), bright + text_ink("100"));
}

namespace {
struct counting_status {
  int calls = 0;
  void refresh(zoned_sink& sink, time::instant) noexcept {
    ++calls;
    sink.status("host");
  }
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

TEST_CASE("zoned: the paint task draws a frame each interval while a line is live, and sleeps "
          "until the status is due when nothing moves") {
  screen s;
  exec::executor ex{time::clock_ref(s.clock)};
  io::cancel_source stop;
  counting_status status;
  ex.spawn(paint(s.sink, ex, status, stop.token()), "paint");
  settle(ex);
  CHECK_EQ(status.calls, 1);
  CHECK_EQ(s.sink.stats().frames, 1u);
  s.clock.at = s.clock.at + frame_interval;
  settle(ex);
  CHECK(ex.next_timer() == time::instant{} + zoned_status_period); // asleep, no poll
  auto op = s.lg.start<log::cat::http, "GET /">();
  s.drain();
  CHECK(ex.has_ready()); // the write woke it
  settle(ex);
  const std::uint64_t frames = s.sink.stats().frames;
  for (int i = 1; i <= 4; ++i) {
    s.clock.at = s.clock.at + frame_interval;
    settle(ex);
  }
  CHECK_EQ(s.sink.stats().frames, frames + 4);
  op.done<"200">();
  s.drain();
  stop.request_cancel();
  settle(ex);
}
