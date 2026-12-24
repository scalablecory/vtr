// web_host::display_out, the UEFI host's display in its sink fan-out, driven as the image
// drives it: host_events' clock changes (the RTC's time, then NTP's) reach the display's
// marked sink with the instant each holds from, so a line logged before a change but drawn
// after it keeps the time it was logged with; without a display nothing is drawn or touched.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include <vtr/log/logger.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/text_grid/log_sink.hpp>
#include <vtr/web_host/display_out.hpp>
#include <vtr/web_host/event_log.hpp>

using namespace vtr;

namespace {

// A clock that reads what the test set.
struct manual_clock {
  time::instant at{};
  time::instant now() const noexcept { return at; }
};

using display_type = web_host::display_out<text_grid::marked_log_sink>;
using events_type = web_host::host_events<web::event_log, log::sinks<display_type>, true>;

// A 640 by 480 framebuffer in RAM, its grid and the grid's marked sink, as the UEFI host
// opens them over the firmware's framebuffer (host_log.hpp's open_display).
struct screen {
  std::vector<std::byte> pixels = std::vector<std::byte>(std::size_t{640} * 480 * 4);
  text_grid::framebuffer_view view{pixels.data(), 640, 480, 640, text_grid::bgrx_8888};
  std::vector<text_grid::cell> cells = std::vector<text_grid::cell>(text_grid::cells_needed(view));
  text_grid::grid grid{view, cells};
  text_grid::marked_log_sink sink{grid, {.uptime_origin = {}}};
};

// Screen row `row` as text (ASCII cells only), trailing spaces dropped.
std::string row_text(const text_grid::grid& g, std::uint32_t row) {
  std::string s;
  for (std::uint32_t c = 0; c < g.layout().columns; ++c)
    s += static_cast<char>(text_grid::font_8x16::code_points[g.at(row, c).glyph]);
  while (!s.empty() && s.back() == ' ')
    s.pop_back();
  return s;
}

time::instant ms(std::int64_t n) { return time::instant{} + time::milliseconds(n); }

// 1970-01-02 03:04:05.678 UTC, in POSIX nanoseconds.
constexpr std::int64_t rtc_unix_ns = ((27 * 60 + 4) * 60 + 5) * 1'000'000'000LL + 678'000'000LL;

} // namespace

TEST_CASE("display out: each line keeps the time in force when it was logged, across the RTC's "
          "time and NTP's") {
  manual_clock clock;
  screen fx;
  events_type events(time::clock_ref(clock), log::sinks<display_type>(display_type{&fx.sink}));
  auto& lg = events.logger();
  clock.at = ms(20);
  lg.info<log::cat::app, "before any time">();
  // The RTC's time from 50 ms on: 03:04:05.678 at instant 0.
  clock.at = ms(50);
  events.ntp_rtc_time(rtc_unix_ns + clock.at.ns);
  // Drawn after the change, before the next (a sink keeps one change back, log::line_clock).
  lg.drain_some(1);
  clock.at = ms(100);
  lg.info<log::cat::http, "a">();
  // NTP's time from 200 ms on, two seconds ahead of the RTC's; "a" is drawn after it.
  clock.at = ms(200);
  events.ntp_wall_time(rtc_unix_ns + 2'000'000'000LL + clock.at.ns);
  lg.info<log::cat::ntp, "b">();
  lg.drain_some(8);
  CHECK_EQ(row_text(fx.grid, 1), std::string("+0.020 I app  before any time"));
  CHECK_EQ(row_text(fx.grid, 2), std::string("~03:04:05.77 I http a"));
  CHECK_EQ(row_text(fx.grid, 3), std::string("03:04:07.878 I ntp  b"));
}

TEST_CASE("display out: without a display the clock's changes and the lines go nowhere") {
  manual_clock clock;
  screen fx;
  events_type events(time::clock_ref(clock), log::sinks<display_type>(display_type{}));
  clock.at = ms(50);
  events.ntp_rtc_time(rtc_unix_ns + clock.at.ns);
  events.logger().info<log::cat::app, "a">();
  events.ntp_wall_time(rtc_unix_ns + clock.at.ns);
  events.logger().info<log::cat::app, "b">();
  events.logger().drain_some(8);
  CHECK(events.utc_offset().has_value());
  CHECK_EQ(row_text(fx.grid, 1), std::string());
  // The sink no display_out points at was never told of the clock: it draws the uptime.
  log::logger<log::config, log::sinks<text_grid::marked_log_sink&>> direct{
      time::clock_ref(clock), log::sinks<text_grid::marked_log_sink&>(fx.sink)};
  direct.info<log::cat::app, "c">();
  direct.drain_some(8);
  CHECK_EQ(row_text(fx.grid, 1), std::string("+0.050 I app  c"));
}
