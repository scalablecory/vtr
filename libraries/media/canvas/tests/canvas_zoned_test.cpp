// The zoned display (zoned_sink.hpp): operations into lines (start, progress, done, failed,
// cancelled, an event, a drop warning), pinning a live line at its zone's foot, a zone with
// more live operations than slots, the status bar's counts, the pixels a line's mark draws,
// repainting only what changed (nothing for a still screen), and the paint task's timing.
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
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

// Lane `lane`'s track at scale 1 on the 1024 by 768 screen, as tools/test-runner/
// screen_text.py's read_waterfall reads it: per sub-row in use (a band of the track's inner
// rows with pixels not of the track's colour), its bars (runs of such pixels), the now mark
// and anything from `stop` on left out.
std::vector<int> bands(const screen& s, std::size_t lane, std::int32_t stop = 1024 - 84 - 2) {
  const std::int32_t top = 78 + 24 * static_cast<std::int32_t>(lane) + 3;
  std::vector<int> out;
  int band = 0;
  for (std::int32_t y = top + 1; y < top + 13; ++y) {
    int runs = 0;
    bool inked = false;
    for (std::int32_t x = 74 + 4; x < stop; ++x) {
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
  s.paint();
  // The badge's text ends a glyph before the track's end: up to three glyphs before it.
  const std::int32_t badge = 74 + 866 - 8 - 3 * 8;
  CHECK_EQ(bands(s, 0, badge - 2), (std::vector<int>{1, 1, 1}));
  std::size_t ink = 0;
  for (std::int32_t y = 78; y < 78 + 20; ++y)
    for (std::int32_t x = badge; x < 74 + 866 - 8; ++x)
      ink += s.pixel(x, y) == config.palette.text ? 1 : 0;
  CHECK(ink >= 10);
  for (auto& op : open)
    op.done<"200">();
  // A lane within its sub-rows has no badge there.
  screen within;
  auto one = within.lg.start<log::cat::http, "GET /one">();
  within.at(500);
  within.paint();
  std::size_t none = 0;
  for (std::int32_t y = 78; y < 78 + 20; ++y)
    for (std::int32_t x = badge; x < 74 + 866 - 8; ++x)
      none += within.pixel(x, y) == config.palette.text ? 1 : 0;
  CHECK_EQ(none, 0u);
  one.done<"200">();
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
  CHECK(s.paint()); // the bar leaves: one more frame
  CHECK(!s.sink.dirty());
  const std::uint64_t still = s.sink.stats().still;
  CHECK(!s.paint());
  CHECK_EQ(s.sink.stats().still, still + 1);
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
