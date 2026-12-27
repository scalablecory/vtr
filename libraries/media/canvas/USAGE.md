# canvas: shapes and a live log on a bare framebuffer

A board with a display and no operating system has memory that lights up. This library
draws into memory of your own (anti-aliased rings, rounded bars, a check and a cross,
text) and copies to the screen only what changed. On it sits the zoned display: hand it
your program's log, and every operation in flight shows as a line with a spinning ring,
then a check or a cross, and as a bar in a waterfall of the last seconds.

## A first program

A web server's screen. The program logs what a web server does: requests, a handshake,
lookups, a lease renewal, a time query and a name claim. Each is an operation of `log`
(decision 0244): a start, its progress, its end. The display takes the logger's records
like any sink, and `paint` draws them as they are at that instant.

<!-- example: examples/zoned_display.cpp -->
```cpp
// A zoned display of a web server's log: requests, a TLS handshake, lookups, a lease renewal,
// an NTP query and an mDNS claim, some ended and some in flight, drawn into a 1280 by 800
// screen in memory. It prints what each zone's rows show; given a path, it also saves the
// screen there as a PPM image.
#include <cstdio>
#include <string_view>
#include <vector>
#include <vtr/canvas/zoned_sink.hpp>
#include <vtr/log/logger.hpp>

using namespace vtr;

namespace {
// The time the log reads: set by the scene as it goes.
struct scene_clock {
  time::instant at{};
  time::instant now() const noexcept { return at; }
};

constexpr canvas::lane_spec lanes[] = {
    {.category = log::cat::http.id, .name = "HTTP", .ink = 0x7aaeff, .zone = 0, .served = true},
    {.category = log::cat::tls.id, .name = "TLS", .ink = 0x6fd6a8, .zone = 0},
    {.category = log::cat::dns.id, .name = "DNS", .ink = 0x5fd0d8, .zone = 1},
    {.category = log::cat::ntp.id, .name = "NTP", .ink = 0xb79cff, .zone = 2},
    {.category = log::cat::dhcp.id, .name = "DHCP", .ink = 0xf5b26b, .zone = 1},
    {.category = log::cat::mdns.id, .name = "mDNS", .ink = 0xf49ac1, .zone = 1},
};
// Web across the screen; below it Network and Time side by side, sharing their row.
constexpr canvas::zone_spec zones[] = {
    {"Web", 9}, {"Network", 9}, {.name = "Time", .beside = true}};

const char* mark(canvas::line_state state) {
  switch (state) {
  case canvas::line_state::live:
    return "o";
  case canvas::line_state::done:
    return "v";
  case canvas::line_state::failed:
    return "x";
  case canvas::line_state::cancelled:
    return "-";
  case canvas::line_state::unknown:
    return "?";
  case canvas::line_state::event:
    return ".";
  }
  return " ";
}
} // namespace

int main(int argc, char** argv) {
  // The back buffer the sink draws in, and the screen it presents to (here memory too).
  std::vector<std::uint32_t> back(1280 * 800);
  std::vector<std::byte> front(1280 * 800 * 4);
  canvas::zoned_sink display(canvas::surface(back, 1280, 800, 1280),
                             {front.data(), 1280, 800, 1280, text_grid::bgrx_8888},
                             {.lanes = lanes, .zones = zones});
  scene_clock clock;
  log::logger<log::config, log::sinks<canvas::zoned_sink&>> lg{
      time::clock_ref(clock), log::sinks<canvas::zoned_sink&>(display)};
  const auto at = [&](std::int64_t ms) { clock.at = time::instant{} + time::milliseconds(ms); };

  at(100);
  auto renew = lg.start<log::cat::dhcp, "renew {address}">(std::string_view("192.168.100.20"));
  renew.progress<"REQUEST sent to {server}">(std::string_view("192.168.100.1"));
  at(400);
  auto stream =
      lg.start<log::cat::http, "GET /log (event stream) from {peer}">(std::string_view("fd01::99"));
  stream.progress<"streaming, {n} events">(41);
  at(900);
  auto claim = lg.start<log::cat::mdns, "probe {name}">(std::string_view("vtr.local"));
  claim.progress<"probe 2 of 3">();
  for (int i = 0; i < 5; ++i) {
    at(1200 + 300 * i);
    auto hello = lg.start<log::cat::tls, "handshake from {peer}">(std::string_view("fd01::4a"));
    auto page = lg.start<log::cat::http, "GET / from {peer}">(std::string_view("fd01::4a"));
    at(1208 + 300 * i);
    hello.done<"TLS 1.3, h2">();
    page.done<"200, 14.1 KB">();
  }
  at(2700);
  auto lookup = lg.start<log::cat::dns, "AAAA {name}">(std::string_view("upstream.test"));
  auto now = lg.start<log::cat::http, "GET /now from {peer}">(std::string_view("192.168.100.31"));
  now.progress<"fetching {host}">(std::string_view("upstream.test"));
  at(2731);
  lookup.done<"2 answers, ttl 30 s">();
  at(2800);
  auto missing = lg.start<log::cat::dns, "A {name}">(std::string_view("nowhere.test"));
  at(2812);
  missing.failed<"no such name">();
  auto query = lg.start<log::cat::ntp, "query {server}">(std::string_view("time.local [fd01::3]"));
  at(2830);
  query.done<"offset -0.8 ms">();
  lg.info<log::cat::mdns, "answer {name} AAAA to {peer}">(std::string_view("vtr.local"),
                                                          std::string_view("fd01::99"));
  at(3000);
  lg.drain_some(256);
  display.status("vtr.local  192.168.100.20  fd01::20");
  // A lane's height moves toward what its bars need a step each frame: ten settle it.
  for (int frame = 0; frame < 10; ++frame)
    display.paint(clock.at);

  for (std::size_t zone = 0; zone < 3; ++zone) {
    std::printf("%s\n", zones[zone].name.data());
    for (std::uint32_t row = 0; row < display.zone_rows(zone); ++row) {
      const auto shown = display.shown(zone, row);
      if (shown.id == 0 && shown.label.empty())
        continue;
      std::printf("  %s %-6.*s %.*s%s%.*s%s\n", mark(shown.state),
                  static_cast<int>(shown.category.size()), shown.category.data(),
                  static_cast<int>(shown.label.size()), shown.label.data(),
                  shown.text.empty() ? "" : ": ", static_cast<int>(shown.text.size()),
                  shown.text.data(), shown.pinned ? " (pinned)" : "");
    }
  }
  std::printf("%u in flight, %llu served\n", display.in_flight(),
              static_cast<unsigned long long>(display.served()));
  if (argc > 1) { // the screen as a PPM image
    std::FILE* out = std::fopen(argv[1], "wb");
    if (out == nullptr)
      return 1;
    std::fprintf(out, "P6\n1280 800\n255\n");
    for (const std::uint32_t pixel : back) {
      const unsigned char rgb[3] = {static_cast<unsigned char>(pixel >> 16),
                                    static_cast<unsigned char>(pixel >> 8),
                                    static_cast<unsigned char>(pixel)};
      std::fwrite(rgb, 1, 3, out);
    }
    std::fclose(out);
  }
  renew.done<"ACK, lease 3600 s">();
  stream.done<"closed by peer">();
  claim.done<"no conflict, announced">();
  now.done<"200">();
  lg.drain_some(16);
  return 0;
}
```

What it prints, the rows of each zone (`o` live, `v` done, `x` failed, `.` an event):

<!-- output: examples/zoned_display.out -->
```text
Web
  v TLS    handshake from fd01::4a: TLS 1.3, h2
  v HTTP   GET / from fd01::4a: 200, 14.1 KB
  v TLS    handshake from fd01::4a: TLS 1.3, h2
  v HTTP   GET / from fd01::4a: 200, 14.1 KB
  v TLS    handshake from fd01::4a: TLS 1.3, h2
  v HTTP   GET / from fd01::4a: 200, 14.1 KB
  v TLS    handshake from fd01::4a: TLS 1.3, h2
  v HTTP   GET / from fd01::4a: 200, 14.1 KB
  o HTTP   GET /now from 192.168.100.31: fetching upstream.test
  o HTTP   GET /log (event stream) from fd01::99: streaming, 41 events (pinned)
Network
  o DHCP   renew 192.168.100.20: REQUEST sent to 192.168.100.1
  o mDNS   probe vtr.local: probe 2 of 3
  v DNS    AAAA upstream.test: 2 answers, ttl 30 s
  x DNS    A nowhere.test: no such name
  . mDNS   answer vtr.local AAAA to fd01::99
Time
  v NTP    query time.local [fd01::3]: offset -0.8 ms
4 in flight, 5 served
```

On a device, the back buffer comes from the page heap (4 MiB at 1280 by 800) and the
framebuffer from the firmware (UEFI GOP); the paint task,
`canvas::paint(sink, timers, status, stop)` (and the host's `scan_corner` after `stop`
when it shows a scan code), runs on the log's core: it draws a frame every 50 ms while
something is live or a bar is in the window, and sleeps when the screen is still. A lane
grows while its operations overlap and shrinks when idle, a few pixels a frame, which is
why the example paints ten frames before it saves the screen. The Time zone is marked
`.beside = true`, so it shares the Network zone's row; its rows then have no start time
and a narrower state. On a screen under 1200 pixels wide (at scale 1) half a row would
leave a label too few glyphs, so such zones are stacked in their row instead, each at the
full width.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Check what the screen shows

The sink tells you what each row shows without reading pixels: `shown(zone, row)` gives
its operation's id, state, category, label and state text, and whether it is pinned at the
zone's foot. The example prints them, which is what its test compares:

<!-- example: examples/zoned_display.cpp#rows -->
```cpp
for (std::size_t zone = 0; zone < 3; ++zone) {
  std::printf("%s\n", zones[zone].name.data());
  for (std::uint32_t row = 0; row < display.zone_rows(zone); ++row) {
    const auto shown = display.shown(zone, row);
    if (shown.id == 0 && shown.label.empty())
      continue;
    std::printf("  %s %-6.*s %.*s%s%.*s%s\n", mark(shown.state),
                static_cast<int>(shown.category.size()), shown.category.data(),
                static_cast<int>(shown.label.size()), shown.label.data(),
                shown.text.empty() ? "" : ": ", static_cast<int>(shown.text.size()),
                shown.text.data(), shown.pinned ? " (pinned)" : "");
  }
}
std::printf("%u in flight, %llu served\n", display.in_flight(),
            static_cast<unsigned long long>(display.served()));
```

For the looks, save the back buffer and open it once. A PPM is the shortest image file to
write: a header, then three bytes a pixel.

<!-- example: examples/zoned_display.cpp#save -->
```cpp
if (argc > 1) { // the screen as a PPM image
  std::FILE* out = std::fopen(argv[1], "wb");
  if (out == nullptr)
    return 1;
  std::fprintf(out, "P6\n1280 800\n255\n");
  for (const std::uint32_t pixel : back) {
    const unsigned char rgb[3] = {static_cast<unsigned char>(pixel >> 16),
                                  static_cast<unsigned char>(pixel >> 8),
                                  static_cast<unsigned char>(pixel)};
    std::fwrite(rgb, 1, 3, out);
  }
  std::fclose(out);
}
```

The QEMU tests read such a screen back from its pixels with
`tools/test-runner/screen_text.py --zones`: the status bar, each lane's bars by sub-row,
and each zone's rows.

## When it goes wrong

Nothing throws. A surface over too little memory, a config with no lanes or a lane in a
zone that does not exist, or a screen under 640 by 400 draws nothing: check
`sink.drawing()` once at start-up. Records it cannot place are counted, not refused: an
end of an operation it never saw is `stats().orphans`; an operation started while all 32
lines of its zone were live is `stats().untracked`, still counted in flight. After a log
ring dropped records, the lines that were open show "?" and "unknown: records were lost"
until their end comes.

## Testing your program

`sink.shown(zone, row)` gives what a row shows (its operation's id, state, label, state
text, whether it is pinned), as the example prints it; test those, not pixels. For the
looks, save the back buffer as the example does with a path argument, look at it once.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It turns a log into a screen worth watching, with no allocation and no operating system.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `{.category = log::cat::http.id, .name = "HTTP", .ink = 0x7aaeff, .zone = 0, .served = true},`
  breaks 2: a lane names its zone by index and its colour by number. Wanted: zones and
  lanes declared together, colours from a `vtr::theme`.
- `display.paint(clock.at);` breaks 5: a program without the paint task must know when to
  paint. Wanted: `display.next_frame()`, the instant the next frame is due.
- A label longer than 64 bytes is cut where the line keeps it, not where the screen does.
  Wanted: labels as long as the row shows.
