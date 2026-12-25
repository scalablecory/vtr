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

  // guide: rows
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
  // guide: end
  // guide: save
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
  // guide: end
  renew.done<"ACK, lease 3600 s">();
  stream.done<"closed by peer">();
  claim.done<"no conflict, announced">();
  now.done<"200">();
  lg.drain_some(16);
  return 0;
}
