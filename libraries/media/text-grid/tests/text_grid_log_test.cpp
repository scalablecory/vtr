// text_grid::log_sink: a record's line on the grid is the console's line, coloured as the
// console colours it; the status line; and the paint task's coalescing, wake-up and status
// period on an executor with a clock the test moves.
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/exec/executor.hpp>
#include <vtr/log/console.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/text_grid/log_sink.hpp>

using namespace vtr;
using namespace vtr::text_grid;

namespace {

// A clock that reads what the test set.
struct manual_clock {
  time::instant at{};
  time::instant now() const noexcept { return at; }
};

// A console output that keeps what it is given.
struct string_out {
  std::string* text;
  void write(std::string_view s) noexcept { text->append(s); }
};

// A framebuffer of `w` by `h` 32-bit pixels, a grid over it, and a sink on the grid.
struct screen_fixture {
  std::vector<std::byte> pixels;
  std::vector<cell> cells;
  grid screen;
  log_sink sink;
  screen_fixture(std::uint32_t w, std::uint32_t h, time::instant origin)
      : pixels(std::size_t{w} * h * 4), cells(cells_needed(view(w, h, pixels))),
        screen(view(w, h, pixels), cells), sink(screen, {.uptime_origin = origin}) {}
  static framebuffer_view view(std::uint32_t w, std::uint32_t h, std::vector<std::byte>& p) {
    return {p.data(), w, h, w, bgrx_8888};
  }
};

using display_logger = log::logger<log::config, log::sinks<log_sink&>>;
using console_logger = log::logger<log::config, log::sinks<log::console_sink<string_out>>>;

// Screen row `row` as text (ASCII cells only), trailing spaces dropped.
std::string row_text(const grid& g, std::uint32_t row) {
  std::string s;
  for (std::uint32_t c = 0; c < g.layout().columns; ++c)
    s += static_cast<char>(font_8x16::code_points[g.at(row, c).glyph]);
  while (!s.empty() && s.back() == ' ')
    s.pop_back();
  return s;
}

attribute attr_at(const grid& g, std::uint32_t row, std::uint32_t column) {
  return unpack(g.at(row, column).colors);
}

// The same record through a console sink (no colours) and through the display sink: the
// console's line, without its newline, and the display's first log row.
struct both {
  manual_clock clock;
  std::string console_text;
  console_logger console{time::clock_ref(clock),
                         log::sinks<log::console_sink<string_out>>(log::console_sink<string_out>(
                             string_out{&console_text}, {.colors = false, .uptime_origin = {}}))};
  screen_fixture fx{1024, 768, {}};
  display_logger display{time::clock_ref(clock), log::sinks<log_sink&>(fx.sink)};

  void drain() {
    console.drain_some(64);
    display.drain_some(64);
  }
};

// A paint task's status source: counts its calls and sets the status to their number.
struct counting_status {
  int calls = 0;
  void refresh(log_sink& sink, time::instant) noexcept {
    ++calls;
    sink.status(calls % 2 == 1 ? "status odd" : "status even");
  }
};

// Runs ready tasks and due timers until nothing is left to do now. Bounded, so a spin fails
// the test instead of hanging it.
void settle(exec::executor& ex) {
  for (int i = 0; i < 1000; ++i) {
    std::size_t n = ex.fire_timers();
    n += ex.run_ready(1);
    if (n == 0 && !ex.has_ready())
      return;
  }
  const bool settled = false; // still busy after 1000 steps: a spin
  CHECK(settled);
}

// The paint task on an executor over a screen.
struct painter {
  manual_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  io::cancel_source stop;
  screen_fixture fx{640, 480, {}};
  counting_status status;
  display_logger lg{time::clock_ref(clock), log::sinks<log_sink&>(fx.sink)};
  painter() { ex.spawn(paint(fx.sink, ex, status, stop.token()), "paint"); }
  ~painter() {
    stop.request_cancel();
    settle(ex);
  }
  std::uint64_t paints() const { return fx.screen.stats().paints; }
  void advance(time::duration d) {
    clock.at = clock.at + d;
    settle(ex);
  }
};

} // namespace

TEST_CASE("log sink: a record's display line is the console's line") {
  both b;
  b.clock.at = time::instant{} + time::milliseconds(2051);
  const io::ipv4_address addr = io::ipv4_address::from_octets(10, 0, 2, 15);
  b.display.info<log::cat::dhcp, "lease {addr} for {lease_s}s">(addr, std::uint64_t{86400});
  b.console.info<log::cat::dhcp, "lease {addr} for {lease_s}s">(addr, std::uint64_t{86400});
  b.drain();
  CHECK_EQ(row_text(b.fx.screen, 1), std::string("+2.051 I dhcp lease 10.0.2.15 for 86400s"));
  CHECK_EQ(b.console_text, row_text(b.fx.screen, 1) + "\n");
  CHECK_EQ(row_text(b.fx.screen, 2), std::string()); // one line, one row
}

TEST_CASE("log sink: a short category is padded to the console's columns") {
  both b;
  b.display.info<log::cat::log, "x">();
  b.console.info<log::cat::log, "x">();
  b.drain();
  CHECK_EQ(row_text(b.fx.screen, 1), std::string("+0.000 I log  x"));
  CHECK_EQ(b.console_text, row_text(b.fx.screen, 1) + "\n");
}

TEST_CASE("log sink: a field text is escaped as the console escapes it") {
  both b;
  b.display.warning<log::cat::http, "GET {path}">(std::string_view("/a\x1b[2Jb"));
  b.drain();
  CHECK_EQ(row_text(b.fx.screen, 1), std::string("+0.000 W http GET /a\\x1b[2Jb"));
}

TEST_CASE("log sink: the level letter, the category and a warning's message take their colours") {
  both b;
  b.display.info<log::cat::dhcp, "ok">();
  b.display.warning<log::cat::tls, "bad">();
  b.drain();
  const grid& g = b.fx.screen;
  const attribute plain{};
  // "+0.000 I dhcp ok": the time, the letter at 7, the category at 9 to 12, the message at 14.
  CHECK(attr_at(g, 1, 0) == plain);
  CHECK(attr_at(g, 1, 6) == plain);
  CHECK(attr_at(g, 1, 7) ==
        (attribute{static_cast<color>(log::level_color(log::level::info)), color::black}));
  CHECK(attr_at(g, 1, 8) == plain);
  CHECK(attr_at(g, 1, 9) == (attribute{static_cast<color>(log::cat::dhcp.color), color::black}));
  CHECK(attr_at(g, 1, 12) == (attribute{static_cast<color>(log::cat::dhcp.color), color::black}));
  CHECK(attr_at(g, 1, 13) == plain);
  CHECK(attr_at(g, 1, 14) == plain); // an info message is plain
  const attribute warn{static_cast<color>(log::level_color(log::level::warning)), color::black};
  CHECK(attr_at(g, 2, 7) == warn);
  CHECK(attr_at(g, 2, 9) == (attribute{static_cast<color>(log::cat::tls.color), color::black}));
  CHECK(attr_at(g, 2, 14) == warn); // a warning's message in the level's colour
  CHECK(attr_at(g, 2, 16) == warn);
}

namespace {
// One request with a child lookup, on logger `lg`: a start, the child's start and failed
// end, a progress, the request's end, at the instants the clock gives them.
template <class Logger>
void request_with_lookup(Logger& lg, manual_clock& clock) {
  auto request = lg.template start<log::cat::http, "GET {path}">(std::string_view("/now"));
  auto lookup =
      lg.template start<log::cat::dns, "A {name}">(request.id(), std::string_view("up.test"));
  clock.at = clock.at + time::milliseconds(14);
  lookup.template failed<"no such name">();
  request.template progress<"retrying">();
  clock.at = clock.at + time::milliseconds(29);
  request.template done<"{code}">(std::uint16_t{502});
}
} // namespace

TEST_CASE("log sink: an operation's lines are the console's: mark, number, parent and time") {
  both b;
  b.clock.at = time::instant{} + time::milliseconds(1204);
  request_with_lookup(b.display, b.clock);
  b.clock.at = time::instant{} + time::milliseconds(1204);
  request_with_lookup(b.console, b.clock);
  b.drain();
  std::string rows;
  for (std::uint32_t row = 1; row <= 5; ++row)
    rows += row_text(b.fx.screen, row) + "\n";
  CHECK_EQ(rows, b.console_text);
  CHECK_EQ(row_text(b.fx.screen, 1), std::string("+1.204 I http > #1 GET /now"));
  CHECK_EQ(row_text(b.fx.screen, 2), std::string("+1.204 I dns  > #2 A up.test (in #1)"));
  CHECK_EQ(row_text(b.fx.screen, 3), std::string("+1.218 W dns  x #2 (14 ms) no such name"));
  CHECK_EQ(row_text(b.fx.screen, 4), std::string("+1.218 I http ~ #1 retrying"));
  CHECK_EQ(row_text(b.fx.screen, 5), std::string("+1.247 I http < #1 (43 ms) 502"));
  CHECK_EQ(row_text(b.fx.screen, 6), std::string());
}

TEST_CASE("log sink: an operation's status draws no row, as the console prints no line") {
  both b;
  auto display_op = b.display.start<log::cat::net, "HTTP client">();
  display_op.status<"HTTP/1.1 · {n} requests">(2u);
  display_op.done<"closed">();
  auto console_op = b.console.start<log::cat::net, "HTTP client">();
  console_op.status<"HTTP/1.1 · {n} requests">(2u);
  console_op.done<"closed">();
  b.drain();
  CHECK_EQ(row_text(b.fx.screen, 1), std::string("+0.000 I net  > #1 HTTP client"));
  CHECK_EQ(row_text(b.fx.screen, 2), std::string("+0.000 I net  < #1 (0 us) closed"));
  CHECK_EQ(row_text(b.fx.screen, 3), std::string());
  CHECK_EQ(b.console_text, row_text(b.fx.screen, 1) + "\n" + row_text(b.fx.screen, 2) + "\n");
}

TEST_CASE("log sink: an operation's aside draws no row, as the console prints no line") {
  both b;
  auto display_op = b.display.start<log::cat::http, "GET /">();
  display_op.aside<"acked at {t}">(time::milliseconds(82));
  display_op.done<"200">();
  auto console_op = b.console.start<log::cat::http, "GET /">();
  console_op.aside<"acked at {t}">(time::milliseconds(82));
  console_op.done<"200">();
  b.drain();
  CHECK_EQ(row_text(b.fx.screen, 1), std::string("+0.000 I http > #1 GET /"));
  CHECK_EQ(row_text(b.fx.screen, 2), std::string("+0.000 I http < #1 (0 us) 200"));
  CHECK_EQ(row_text(b.fx.screen, 3), std::string());
  CHECK_EQ(b.console_text, row_text(b.fx.screen, 1) + "\n" + row_text(b.fx.screen, 2) + "\n");
}

TEST_CASE("log sink: a marked sink draws no row for a status or an aside either") {
  manual_clock clock;
  std::vector<std::byte> pixels(std::size_t{640} * 480 * 4);
  const framebuffer_view at{pixels.data(), 640, 480, 640, bgrx_8888};
  std::vector<cell> cells(cells_needed(at));
  grid screen(at, cells);
  marked_log_sink sink(screen, {.uptime_origin = {}});
  log::logger<log::config, log::sinks<marked_log_sink&>> lg{time::clock_ref(clock),
                                                            log::sinks<marked_log_sink&>(sink)};
  auto op = lg.start<log::cat::net, "HTTP client">();
  op.status<"HTTP/1.1">();
  op.aside<"acked at {t}">(time::milliseconds(82));
  op.done<"closed">();
  lg.drain_some(8);
  CHECK_EQ(row_text(screen, 1), std::string("+0.000 I net  > #1 HTTP client"));
  CHECK_EQ(row_text(screen, 2), std::string("+0.000 I net  < #1 (0 us) closed"));
}

TEST_CASE("log sink: an operation's mark takes its kind's colour, its number is plain") {
  both b;
  request_with_lookup(b.display, b.clock);
  b.drain();
  const grid& g = b.fx.screen;
  const auto mark = [](log::kind what) {
    return attribute{static_cast<color>(log::kind_color(what)), color::black};
  };
  // "+0.000 I http > #1 ...": the mark at 14, its number from 16.
  CHECK(attr_at(g, 1, 14) == mark(log::kind::start));
  CHECK(attr_at(g, 1, 16) == attribute{});
  CHECK(attr_at(g, 3, 14) == mark(log::kind::failed));
  CHECK(attr_at(g, 4, 14) == mark(log::kind::progress));
  CHECK(attr_at(g, 5, 14) == mark(log::kind::done));
  CHECK(attr_at(g, 5, 16) == attribute{});
}

TEST_CASE("log sink: lines show UTC once an offset is set, uptime again once cleared") {
  both b;
  // 1970-01-02 03:04:05.678 UTC at instant 0.
  b.fx.sink.set_utc_offset(
      time::duration{((27 * 60 + 4) * 60 + 5) * 1'000'000'000LL + 678'000'000LL}, b.clock.at);
  b.display.info<log::cat::app, "a">();
  b.drain();
  CHECK_EQ(row_text(b.fx.screen, 1), std::string("03:04:05.678 I app  a"));
  b.fx.sink.clear_utc_offset(b.clock.at);
  b.display.info<log::cat::app, "b">();
  b.drain();
  CHECK_EQ(row_text(b.fx.screen, 2), std::string("+0.000 I app  b"));
}

TEST_CASE("log sink: a marked sink draws an approximate UTC as the console does, then UTC") {
  manual_clock clock;
  std::vector<std::byte> pixels(std::size_t{640} * 480 * 4);
  const framebuffer_view at{pixels.data(), 640, 480, 640, bgrx_8888};
  std::vector<cell> cells(cells_needed(at));
  grid screen(at, cells);
  marked_log_sink sink(screen, {.uptime_origin = {}});
  log::logger<log::config, log::sinks<marked_log_sink&>> lg{time::clock_ref(clock),
                                                            log::sinks<marked_log_sink&>(sink)};
  std::string console_text;
  using marked_console = log::console_sink<string_out, true>;
  log::logger<log::config, log::sinks<marked_console>> console{
      time::clock_ref(clock),
      log::sinks<marked_console>(
          marked_console(string_out{&console_text}, {.colors = false, .uptime_origin = {}}))};
  // 1970-01-02 03:04:05.678 UTC at instant 0, approximate: both draw ~03:04:05.67.
  const time::duration utc{((27 * 60 + 4) * 60 + 5) * 1'000'000'000LL + 678'000'000LL};
  sink.set_approximate_utc_offset(utc, clock.at);
  console.sinks().get<0>().set_approximate_utc_offset(utc, clock.at);
  lg.info<log::cat::app, "a">();
  console.info<log::cat::app, "a">();
  lg.drain_some(8);
  console.drain_some(8);
  CHECK_EQ(row_text(screen, 1), std::string("~03:04:05.67 I app  a"));
  CHECK_EQ(console_text, row_text(screen, 1) + "\n");
  sink.set_utc_offset(utc, clock.at);
  lg.info<log::cat::app, "b">();
  lg.drain_some(8);
  CHECK_EQ(row_text(screen, 2), std::string("03:04:05.678 I app  b"));
  sink.clear_utc_offset(clock.at);
  lg.info<log::cat::app, "c">();
  lg.drain_some(8);
  CHECK_EQ(row_text(screen, 3), std::string("+0.000 I app  c"));
  // Its records wake a sleeping paint task as log_sink's do.
  io::cancel_source waker;
  sink.set_waker(&waker);
  lg.info<log::cat::app, "d">();
  lg.drain_some(8);
  CHECK(waker.requested());
  sink.set_waker(nullptr);
}

TEST_CASE("log sink: a record logged before a change of the wall clock is drawn as the console "
          "printed it") {
  // The paced console prints a record before the display draws it; a change of the offset
  // in between (NTP's time replacing the RTC's) leaves both lines as the record was logged.
  manual_clock clock;
  std::vector<std::byte> pixels(std::size_t{640} * 480 * 4);
  const framebuffer_view at{pixels.data(), 640, 480, 640, bgrx_8888};
  std::vector<cell> cells(cells_needed(at));
  grid screen(at, cells);
  marked_log_sink sink(screen, {.uptime_origin = {}});
  log::logger<log::config, log::sinks<marked_log_sink&>> lg{time::clock_ref(clock),
                                                            log::sinks<marked_log_sink&>(sink)};
  std::string console_text;
  using marked_console = log::console_sink<string_out, true>;
  log::logger<log::config, log::sinks<marked_console>> console{
      time::clock_ref(clock),
      log::sinks<marked_console>(
          marked_console(string_out{&console_text}, {.colors = false, .uptime_origin = {}}))};
  const time::duration utc{((27 * 60 + 4) * 60 + 5) * 1'000'000'000LL + 678'000'000LL};
  sink.set_approximate_utc_offset(utc, clock.at);
  console.sinks().get<0>().set_approximate_utc_offset(utc, clock.at);
  clock.at = time::instant{} + time::milliseconds(100);
  lg.info<log::cat::http, "a">();
  console.info<log::cat::http, "a">();
  console.drain_some(8);
  clock.at = time::instant{} + time::milliseconds(200);
  sink.set_utc_offset(utc + time::seconds(2), clock.at);
  console.sinks().get<0>().set_utc_offset(utc + time::seconds(2), clock.at);
  lg.drain_some(8);
  CHECK_EQ(row_text(screen, 1), std::string("~03:04:05.77 I http a"));
  CHECK_EQ(console_text, row_text(screen, 1) + "\n");
  // From the change on, NTP's time, unmarked; and back to the uptime from a clear.
  lg.info<log::cat::ntp, "b">();
  lg.drain_some(8);
  CHECK_EQ(row_text(screen, 2), std::string("03:04:07.878 I ntp  b"));
  clock.at = time::instant{} + time::milliseconds(250);
  lg.info<log::cat::ntp, "c">();
  clock.at = time::instant{} + time::milliseconds(300);
  sink.clear_utc_offset(clock.at);
  lg.info<log::cat::ntp, "d">();
  lg.drain_some(8);
  CHECK_EQ(row_text(screen, 3), std::string("03:04:07.928 I ntp  c"));
  CHECK_EQ(row_text(screen, 4), std::string("+0.300 I ntp  d"));
  // A record logged with the RTC's time and drawn after the clock was lost keeps its mark.
  clock.at = time::instant{} + time::milliseconds(400);
  sink.set_approximate_utc_offset(utc, clock.at);
  clock.at = time::instant{} + time::milliseconds(450);
  lg.info<log::cat::ntp, "e">();
  clock.at = time::instant{} + time::milliseconds(500);
  sink.clear_utc_offset(clock.at);
  lg.drain_some(8);
  CHECK_EQ(row_text(screen, 5), std::string("~03:04:06.12 I ntp  e"));
}

TEST_CASE("log sink: a plain sink draws a record logged before the wall clock in uptime") {
  both b;
  b.clock.at = time::instant{} + time::milliseconds(1500);
  b.display.info<log::cat::app, "a">();
  b.clock.at = time::instant{} + time::milliseconds(1600);
  b.fx.sink.set_utc_offset(
      time::duration{((27 * 60 + 4) * 60 + 5) * 1'000'000'000LL + 678'000'000LL}, b.clock.at);
  b.display.info<log::cat::app, "b">();
  b.drain();
  CHECK_EQ(row_text(b.fx.screen, 1), std::string("+1.500 I app  a"));
  CHECK_EQ(row_text(b.fx.screen, 2), std::string("03:04:07.278 I app  b"));
}

TEST_CASE("log sink: the uptime counts from the sink's origin") {
  manual_clock clock;
  screen_fixture fx{640, 480, time::instant{} + time::seconds(5)};
  display_logger lg{time::clock_ref(clock), log::sinks<log_sink&>(fx.sink)};
  clock.at = time::instant{} + time::milliseconds(7250);
  lg.info<log::cat::app, "a">();
  lg.drain_some(8);
  CHECK_EQ(row_text(fx.screen, 1), std::string("+2.250 I app  a"));
}

TEST_CASE("log sink: the status line takes the status attribute") {
  screen_fixture fx{640, 480, {}};
  fx.sink.status("vtr 10.0.2.15");
  CHECK_EQ(row_text(fx.screen, 0), std::string("vtr 10.0.2.15"));
  CHECK(attr_at(fx.screen, 0, 0) == status_attribute);
  CHECK(attr_at(fx.screen, 0, fx.screen.layout().columns - 1) == status_attribute);
}

TEST_CASE("log sink: the paint task paints at once, then refreshes the status every period") {
  painter p;
  settle(p.ex);
  CHECK_EQ(p.status.calls, 1);
  CHECK_EQ(p.paints(), 1u);
  CHECK_EQ(row_text(p.fx.screen, 0), std::string("status odd"));
  p.advance(time::milliseconds(999));
  CHECK_EQ(p.status.calls, 1);
  CHECK_EQ(p.paints(), 1u);
  p.advance(time::milliseconds(1));
  CHECK_EQ(p.status.calls, 2);
  CHECK_EQ(p.paints(), 2u);
  CHECK_EQ(row_text(p.fx.screen, 0), std::string("status even"));
}

TEST_CASE("log sink: an idle paint task sleeps until the status is due, and a record wakes it") {
  painter p;
  settle(p.ex);
  p.advance(paint_interval);
  CHECK(p.ex.next_timer() == p.clock.at - paint_interval + status_period); // no poll
  const std::uint64_t before = p.paints();
  p.lg.info<log::cat::app, "now">();
  p.lg.drain_some(8);
  CHECK(p.ex.has_ready()); // the write woke it
  settle(p.ex);
  CHECK_EQ(p.paints(), before + 1);
  CHECK_EQ(row_text(p.fx.screen, 1), std::string("+0.050 I app  now"));
}

TEST_CASE("log sink: a burst of records is painted once per paint interval") {
  painter p;
  settle(p.ex);
  p.advance(paint_interval);
  const std::uint64_t before = p.paints();
  for (int round = 0; round < 3; ++round) {
    for (int i = 0; i < 10; ++i)
      p.lg.info<log::cat::app, "burst">();
    p.lg.drain_some(64);
    settle(p.ex);
  }
  CHECK_EQ(p.paints(), before + 1); // the first round painted; the rest wait for the interval
  CHECK(p.fx.sink.dirty());
  p.advance(paint_interval - time::milliseconds(1));
  CHECK_EQ(p.paints(), before + 1);
  p.advance(time::milliseconds(1));
  CHECK_EQ(p.paints(), before + 2);
  CHECK(!p.fx.sink.dirty());
}

TEST_CASE("log sink: a scroll's repaint is drawn a pass per resumption, the core free between "
          "passes") {
  manual_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  io::cancel_source stop;
  screen_fixture fx{1024, 768, {}};
  counting_status status;
  display_logger lg{time::clock_ref(clock), log::sinks<log_sink&>(fx.sink)};
  ex.spawn(paint(fx.sink, ex, status, stop.token()), "paint");
  settle(ex);
  REQUIRE(fx.screen.painted());
  clock.at = clock.at + paint_interval;
  settle(ex);
  const std::uint32_t pass = fx.screen.pass_rows();
  REQUIRE(pass < fx.screen.log_rows());
  // The log full and scrolled: every log row to draw again.
  for (std::uint32_t i = 0; i <= fx.screen.log_rows(); ++i)
    lg.info<log::cat::app, "line">();
  while (lg.drain_some(64) != 0) {
  }
  REQUIRE(fx.screen.dirty());
  // One resumption of the paint task at a time: each draws one pass and yields.
  std::uint32_t resumptions = 0;
  std::uint64_t painted = fx.screen.stats().rows_painted;
  for (int step = 0; step < 1000 && fx.screen.dirty(); ++step) { // bounded
    if (ex.run_ready(1) == 0)
      break;
    const std::uint64_t now_painted = fx.screen.stats().rows_painted;
    CHECK(now_painted - painted <= pass);
    if (now_painted != painted)
      ++resumptions;
    painted = now_painted;
  }
  CHECK(!fx.screen.dirty());
  CHECK_EQ(resumptions, (fx.screen.log_rows() + pass - 1) / pass);
  // The paint done, the task sleeps to its next interval: nothing left ready to run.
  CHECK(ex.run_ready(1) == 0);
  stop.request_cancel();
  settle(ex);
}

TEST_CASE("log sink: the paint task ends on stop, and a later write wakes nothing") {
  manual_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  io::cancel_source stop;
  screen_fixture fx{640, 480, {}};
  counting_status status;
  ex.spawn(paint(fx.sink, ex, status, stop.token()), "paint");
  settle(ex);
  stop.request_cancel();
  settle(ex);
  CHECK_EQ(ex.stats().live_tasks, 0u);
  fx.sink.status("after"); // the waker is gone: nothing to request
  CHECK(!ex.has_ready());
}
