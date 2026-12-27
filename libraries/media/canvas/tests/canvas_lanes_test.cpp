// The zoned display's lanes of several categories (lane_spec::categories): each bar in its
// own category's colour and each line in its own category's zone and name, the lane's live
// count and "+N" over all of them, the config's refusal of a category in no zone; and the
// height a waterfall of fewer lanes gives the zones, against the eight-lane layout.
#include <cstdint>
#include <string_view>
#include <vector>
#include <vtr/canvas/zoned_layout.hpp>
#include <vtr/canvas/zoned_sink.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::canvas;

namespace {

struct manual_clock {
  time::instant at{};
  time::instant now() const noexcept { return at; }
};

constexpr color lane_name_ink = 0x808080, dns_ink = 0x5fd0d8, ntp_ink = 0xb79cff,
                dhcp_ink = 0xf5b26b;
// One lane of three categories in two zones, second of five lanes (the others idle, so the
// waterfall's height leaves it its three sub-rows).
constexpr lane_category other[] = {
    {.category = log::cat::dns.id, .name = "DNS", .ink = dns_ink, .zone = 1},
    {.category = log::cat::ntp.id, .name = "NTP", .ink = ntp_ink, .zone = 2},
    {.category = log::cat::dhcp.id, .name = "DHCP", .ink = dhcp_ink, .zone = 1},
};
constexpr lane_spec merged[] = {
    {.category = log::cat::http.id, .name = "HTTP", .ink = 0x7aaeff, .zone = 0, .served = true},
    {.name = "OTHER", .ink = lane_name_ink, .categories = other},
    {.category = log::cat::tls.id, .name = "TLS", .ink = 0x6fd6a8, .zone = 0},
    {.category = log::cat::net.id, .name = "NET", .ink = 0x9fd35f, .zone = 1},
    {.category = log::cat::mdns.id, .name = "mDNS", .ink = 0xf49ac1, .zone = 1},
};
// The same, the second lane of one category: the control the counts are read against.
constexpr lane_spec single[] = {
    {.category = log::cat::http.id, .name = "HTTP", .ink = 0x7aaeff, .zone = 0, .served = true},
    {.category = log::cat::dns.id, .name = "OTHER", .ink = dns_ink, .zone = 1},
    {.category = log::cat::tls.id, .name = "TLS", .ink = 0x6fd6a8, .zone = 0},
    {.category = log::cat::net.id, .name = "NET", .ink = 0x9fd35f, .zone = 1},
    {.category = log::cat::mdns.id, .name = "mDNS", .ink = 0xf49ac1, .zone = 1},
};
constexpr zone_spec zones[] = {{"Web", 9}, {"Network", 6}, {"Time", 3}};

using zoned_logger = log::logger<log::config, log::sinks<zoned_sink&>>;

// A screen `W` by `H` (BGR, as QEMU's), the sink over `config` and a logger writing to it.
template <std::int32_t W, std::int32_t H>
struct screen {
  explicit screen(const zoned_config& config)
      : sink{surface(back, W, H, W), {front.data(), W, H, W, text_grid::bgrx_8888}, config} {}
  manual_clock clock;
  std::vector<std::uint32_t> back = std::vector<std::uint32_t>(std::size_t{W} * H);
  std::vector<std::byte> front = std::vector<std::byte>(std::size_t{W} * H * 4);
  zoned_sink sink;
  zoned_logger lg{time::clock_ref(clock), log::sinks<zoned_sink&>(sink)};

  // Drains and paints at `ms`, a few frames, so the lanes' heights settle.
  void paint(std::int64_t ms) {
    clock.at = time::instant{} + time::milliseconds(ms);
    lg.drain_some(256);
    for (int i = 0; i < 12; ++i)
      sink.paint(clock.at);
  }
  [[nodiscard]] std::uint32_t pixel(std::int32_t x, std::int32_t y) const {
    std::uint32_t v = 0;
    for (int i = 0; i < 3; ++i)
      v |= std::uint32_t{static_cast<std::uint8_t>(
               front[(std::size_t(y) * W + std::size_t(x)) * 4 + std::size_t(i)])}
           << (8 * i);
    return v;
  }
  // The pixels of `ink` in the rows from `top` to `bottom`, from x `left` to `right`.
  [[nodiscard]] int count(color ink, std::int32_t left, std::int32_t right, std::int32_t top,
                          std::int32_t bottom) const {
    int n = 0;
    for (std::int32_t y = top; y < bottom; ++y)
      for (std::int32_t x = left; x < right; ++x)
        n += pixel(x, y) == ink ? 1 : 0;
    return n;
  }
  // The rows of zone `zone` whose category is `name`.
  [[nodiscard]] int rows_of(std::size_t zone, std::string_view name) const {
    int n = 0;
    for (std::size_t r = 0; r < sink.zone_rows(zone); ++r)
      n += sink.shown(zone, r).category == name ? 1 : 0;
    return n;
  }
};
using screen_1024 = screen<1024, 768>;

// The waterfall at scale 1 on a 1024 wide screen: the lanes from y 78 at most three sub-rows
// tall each (44), the tracks from x 74 to 940, the live counts right of them.
constexpr std::int32_t lanes_top = 78, track_left = 74, track_right = 940, lane_most = 44;
// The second lane's rows, below an idle first lane (18).
constexpr std::int32_t second_top = lanes_top + 18, second_bottom = second_top + lane_most;

} // namespace

TEST_CASE("zoned display: a lane of several categories draws each bar in its own category's "
          "colour and each line in its own zone") {
  screen_1024 s{zoned_config{.lanes = merged, .zones = zones}};
  REQUIRE(s.sink.drawing());
  auto lookup = s.lg.start<log::cat::dns, "A upstream">();
  auto query = s.lg.start<log::cat::ntp, "query pool.ntp.org">();
  auto lease = s.lg.start<log::cat::dhcp, "lease">();
  s.paint(500);
  // Each category's bar in its own colour on the one lane's track, none in the lane's.
  CHECK(s.count(dns_ink, track_left, track_right, second_top, second_bottom) > 20);
  CHECK(s.count(ntp_ink, track_left, track_right, second_top, second_bottom) > 20);
  CHECK(s.count(dhcp_ink, track_left, track_right, second_top, second_bottom) > 20);
  CHECK_EQ(s.count(lane_name_ink, track_left, track_right, second_top, second_bottom), 0);
  // The lane's name in its own colour, left of the tracks.
  CHECK(s.count(lane_name_ink, 0, track_left, second_top, second_bottom) > 10);
  // The lines: DNS and DHCP in Network, NTP in Time, under their own names.
  CHECK_EQ(s.rows_of(1, "DNS"), 1);
  CHECK_EQ(s.rows_of(1, "DHCP"), 1);
  CHECK_EQ(s.rows_of(2, "NTP"), 1);
  CHECK_EQ(s.rows_of(1, "OTHER") + s.rows_of(2, "OTHER"), 0);
  lookup.done<"10.0.0.9">();
  query.done<"stratum 2">();
  lease.done<"10.0.0.4">();
}

TEST_CASE("zoned display: a lane of several categories counts the live bars of all of them, "
          "and its +N") {
  // Three live and two more: the live count and the badge read as a lane of one category's
  // with as many bars (the control).
  screen_1024 s{zoned_config{.lanes = merged, .zones = zones}};
  screen_1024 one{zoned_config{.lanes = single, .zones = zones}};
  auto a = s.lg.start<log::cat::dns, "A upstream">();
  auto b = s.lg.start<log::cat::ntp, "query pool.ntp.org">();
  auto c = s.lg.start<log::cat::dhcp, "lease">();
  auto d = s.lg.start<log::cat::ntp, "query time.home.arpa">();
  auto e = s.lg.start<log::cat::dns, "AAAA upstream">();
  std::vector<decltype(one.lg.start<log::cat::dns, "A upstream">())> control;
  for (int i = 0; i < 5; ++i)
    control.push_back(one.lg.start<log::cat::dns, "A upstream">());
  s.paint(500);
  one.paint(500);
  const zoned_palette colors;
  // "5 live" right of the tracks, and "+2" at their right end, in the text's colours.
  const int live = s.count(colors.text_soft, track_right, 1024, second_top, second_bottom);
  CHECK(live > 20);
  CHECK_EQ(live, one.count(colors.text_soft, track_right, 1024, second_top, second_bottom));
  const int badge = s.count(colors.text, track_right - 40, track_right, second_top, second_bottom);
  CHECK(badge > 10);
  CHECK_EQ(badge, one.count(colors.text, track_right - 40, track_right, second_top, second_bottom));
  for (auto* op : {&a, &e})
    op->done<"10.0.0.9">();
  for (auto* op : {&b, &d})
    op->done<"stratum 2">();
  c.done<"10.0.0.4">();
  for (auto& op : control)
    op.done<"10.0.0.9">();
}

TEST_CASE("zoned display: a config with a lane's category in no zone, or too many categories "
          "in a lane, is refused") {
  CHECK((zoned_config{.lanes = merged, .zones = zones}.valid()));
  const lane_category stray[] = {
      {.category = log::cat::dns.id, .name = "DNS", .ink = dns_ink, .zone = 1},
      {.category = log::cat::ntp.id, .name = "NTP", .ink = ntp_ink, .zone = 3},
  };
  const lane_spec strayed[] = {{.name = "OTHER", .ink = 1, .categories = stray}};
  CHECK(!(zoned_config{.lanes = strayed, .zones = zones}.valid()));
  // The lane's own zone is not read when it has categories: one past the zones is no fault.
  const lane_spec own_zone[] = {{.name = "OTHER", .ink = 1, .zone = 7, .categories = other}};
  CHECK((zoned_config{.lanes = own_zone, .zones = zones}.valid()));
  std::vector<lane_category> many(max_lane_categories + 1,
                                  {.category = log::cat::dns.id, .name = "DNS", .zone = 1});
  const lane_spec crowded[] = {{.name = "OTHER", .ink = 1, .categories = many}};
  CHECK(!(zoned_config{.lanes = crowded, .zones = zones}.valid()));
  const lane_spec full[] = {
      {.name = "OTHER", .ink = 1, .categories = std::span(many).first(max_lane_categories)}};
  CHECK((zoned_config{.lanes = full, .zones = zones}.valid()));
}

namespace {
// hello-web's shape on a 1280 by 800 screen: eight lanes of one category, or HTTP, TLS, NET
// and an OTHER of the rest; Web over Network and Time side by side.
constexpr lane_spec eight[] = {
    {.category = log::cat::http.id, .name = "HTTP", .ink = 1, .zone = 0, .served = true},
    {.category = log::cat::tls.id, .name = "TLS", .ink = 2, .zone = 0},
    {.category = log::cat::dns.id, .name = "DNS", .ink = 3, .zone = 1},
    {.category = log::cat::dhcp.id, .name = "DHCP", .ink = 4, .zone = 1},
    {.category = log::cat::mdns.id, .name = "mDNS", .ink = 5, .zone = 1},
    {.category = log::cat::net.id, .name = "NET", .ink = 6, .zone = 1},
    {.category = log::cat::ntp.id, .name = "NTP", .ink = 7, .zone = 2},
    {.category = log::cat::boot.id, .name = "BOOT", .ink = 8, .zone = 0},
};
constexpr lane_category rest[] = {
    {.category = log::cat::dns.id, .name = "DNS", .ink = 3, .zone = 1},
    {.category = log::cat::dhcp.id, .name = "DHCP", .ink = 4, .zone = 1},
    {.category = log::cat::mdns.id, .name = "mDNS", .ink = 5, .zone = 1},
    {.category = log::cat::ntp.id, .name = "NTP", .ink = 7, .zone = 2},
    {.category = log::cat::boot.id, .name = "BOOT", .ink = 8, .zone = 0},
};
constexpr lane_spec four[] = {
    {.category = log::cat::http.id, .name = "HTTP", .ink = 1, .zone = 0, .served = true},
    {.category = log::cat::tls.id, .name = "TLS", .ink = 2, .zone = 0},
    {.category = log::cat::net.id, .name = "NET", .ink = 6, .zone = 1},
    {.name = "OTHER", .ink = 9, .categories = rest},
};
constexpr zone_spec web_zones[] = {{"Web", 9}, {"Network", 9}, {.name = "Time", .beside = true}};
// Where the waterfall's rule lies: under the caption, the lanes' usual pitches and the foot.
constexpr std::int32_t rule_of(std::int32_t lanes) {
  return layout::status_height + layout::caption_top + layout::caption_height +
         layout::caption_gap + lanes * layout::lane_pitch + layout::waterfall_foot - 1;
}
} // namespace

TEST_CASE("zoned display: four lanes make the waterfall four lanes tall, and the zones take "
          "the height the other four had") {
  using screen_1280 = screen<1280, 800>;
  screen_1280 old{zoned_config{.lanes = eight, .zones = web_zones}};
  screen_1280 now{zoned_config{.lanes = four, .zones = web_zones}};
  REQUIRE(old.sink.drawing());
  REQUIRE(now.sink.drawing());
  old.paint(0);
  now.paint(0);
  const zoned_palette colors;
  // The waterfall's rule under four lanes' usual pitches, four pitches higher than eight's.
  static_assert(rule_of(8) - rule_of(4) == 4 * layout::lane_pitch);
  CHECK_EQ(now.pixel(640, rule_of(4)), colors.border);
  CHECK(now.pixel(640, rule_of(8)) != colors.border);
  CHECK_EQ(old.pixel(640, rule_of(8)), colors.border);
  // The 96 pixels freed, split between the two rows of zones: 48 more each, which with what
  // the eight-lane layout's bodies left over (205 and 206 pixels, 9 rows of 21) makes 3 more
  // rows in each zone.
  CHECK_EQ(old.sink.zone_rows(0), 9u);
  CHECK_EQ(old.sink.zone_rows(1), 9u);
  CHECK_EQ(old.sink.zone_rows(2), 9u);
  CHECK_EQ(now.sink.zone_rows(0), 12u);
  CHECK_EQ(now.sink.zone_rows(1), 12u);
  CHECK_EQ(now.sink.zone_rows(2), 12u);
}
