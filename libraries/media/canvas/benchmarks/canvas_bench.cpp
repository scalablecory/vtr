// What the canvas costs: a ring and a rounded rectangle blended in linear light, a line of
// text, presenting a whole 1024 by 768 screen, and the zoned display's frames: the first
// (everything), one with a live line moving (its row and the waterfall), and a still one
// (nothing drawn). 1024 by 768, BGR 8:8:8:8, framebuffer in RAM.
#include <string_view>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/canvas/present.hpp>
#include <vtr/canvas/shapes.hpp>
#include <vtr/canvas/text.hpp>
#include <vtr/canvas/zoned_sink.hpp>
#include <vtr/log/logger.hpp>

using namespace vtr;
using namespace vtr::canvas;

namespace {
constexpr std::uint32_t width = 1024, height = 768;

struct bench_clock {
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

struct screen {
  std::vector<std::uint32_t> back = std::vector<std::uint32_t>(std::size_t{width} * height);
  std::vector<std::byte> front = std::vector<std::byte>(std::size_t{width} * height * 4);
  surface canvas{back, width, height, width};
  text_grid::framebuffer_view view{front.data(), width, height, width, text_grid::bgrx_8888};
};

using bench_logger = log::logger<log::config, log::sinks<zoned_sink&>>;
} // namespace

BENCHMARK("canvas: an activity ring (radius 5.2, 2 wide) and its arc", n) {
  static screen s;
  for (std::uint64_t i = 0; i < n; ++i) {
    ring(s.canvas, {100.5f, 100.5f}, 5.2f, 2, 0x1e2533);
    arc(s.canvas, {100.5f, 100.5f}, 5.2f, 2, static_cast<float>(i % 18) / 18, 0.3f, 0x7aaeff);
    bench::do_not_optimize(s.back);
  }
}

BENCHMARK("canvas: a rounded rectangle 200x10, radius 5, blended at 140", n) {
  static screen s;
  for (std::uint64_t i = 0; i < n; ++i) {
    fill_rounded(s.canvas, {100, 100, 200, 10}, 5, 0x7aaeff, 140);
    bench::do_not_optimize(s.back);
  }
}

BENCHMARK("canvas: a line of 74 characters of text", n) {
  static screen s;
  constexpr std::string_view line =
      "12.345 info  http  GET /items/42 HTTP/1.1 200 0.21 ms from 10.0.2.2:51234";
  for (std::uint64_t i = 0; i < n; ++i) {
    draw_text(s.canvas, 10, 10, line, 0xe4e9f0);
    bench::do_not_optimize(s.back);
  }
}

BENCHMARK("canvas: present a whole 1024x768 screen (BGR, a line copy)", n) {
  static screen s;
  for (std::uint64_t i = 0; i < n; ++i) {
    present(s.canvas, s.canvas.bounds(), s.view);
    bench::do_not_optimize(s.front);
  }
}

BENCHMARK("zoned: the first frame (everything drawn and presented)", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    static screen s;
    zoned_sink sink(s.canvas, s.view, {.lanes = lanes, .zones = zones});
    sink.paint(time::instant{});
    bench::do_not_optimize(s.front);
  }
}

BENCHMARK("zoned: a frame with one live line (its row and the waterfall)", n) {
  static screen s;
  static zoned_sink sink(s.canvas, s.view, {.lanes = lanes, .zones = zones});
  static bench_clock clock;
  static bench_logger lg{time::clock_ref(clock), log::sinks<zoned_sink&>(sink)};
  static auto op = lg.start<log::cat::http, "GET /now from {peer}">(std::string_view("fd01::99"));
  lg.drain_some(8);
  for (std::uint64_t i = 0; i < n; ++i) {
    clock.at = clock.at + frame_interval;
    sink.paint(clock.at);
    bench::do_not_optimize(s.front);
  }
}

BENCHMARK("zoned: a still frame (nothing to draw)", n) {
  static screen s;
  static zoned_sink sink(s.canvas, s.view, {.lanes = lanes, .zones = zones});
  sink.paint(time::instant{});
  for (std::uint64_t i = 0; i < n; ++i) {
    sink.paint(time::instant{} + time::seconds(10));
    bench::do_not_optimize(s.front);
  }
}

VTR_BENCH_MAIN
