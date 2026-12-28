// The zoned display (zoned_sink.hpp) and text drawing (text.hpp) under any input: bytes
// choose a sequence of operations on a small screen (start, progress, a wait and its end,
// the three ends, an event, a drop warning, a paint at a later instant) with texts cut from
// the input, so
// peers' names and paths of any bytes, ends of unknown operations and slots run out all
// reach the drawing. Checks: nothing crashes, the framebuffer's padding past each line and
// a guard after it stay untouched, and the counts stay consistent.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string_view>
#include <vector>
#include <vtr/canvas/text.hpp>
#include <vtr/canvas/zoned_sink.hpp>
#include <vtr/log/logger.hpp>

using namespace vtr;

namespace {
struct fuzz_clock {
  time::instant at{};
  time::instant now() const noexcept { return at; }
};

// DNS and NTP share a lane (lane_spec::categories), each in its own zone.
constexpr canvas::lane_category other[] = {
    {.category = log::cat::dns.id, .name = "DNS", .ink = 0x5fd0d8, .zone = 1},
    {.category = log::cat::ntp.id, .name = "NTP", .ink = 0xb79cff, .zone = 0},
};
constexpr canvas::lane_spec lanes[] = {
    {.category = log::cat::http.id, .name = "HTTP", .ink = 0x7aaeff, .zone = 0, .served = true},
    {.name = "OTHER", .ink = 0xa9b4c4, .categories = other},
};
constexpr canvas::zone_spec zones[] = {{"Web", 2}, {"Network", 1}};

constexpr std::uint32_t width = 640, height = 400, stride = 641;
constexpr std::byte guard{0x5a};
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  std::vector<std::uint32_t> back(std::size_t{width} * height);
  // The framebuffer: `stride` pixels a line, one past the width, and a guard line after.
  std::vector<std::byte> front(std::size_t{stride} * (height + 1) * 4, guard);
  canvas::zoned_sink sink(canvas::surface(back, width, height, width),
                          {front.data(), width, height, stride, text_grid::bgrx_8888},
                          {.lanes = lanes, .zones = zones});
  fuzz_clock clock;
  using logger = log::logger<log::config, log::sinks<canvas::zoned_sink&>>;
  logger lg{time::clock_ref(clock), log::sinks<canvas::zoned_sink&>(sink)};
  using http_op = decltype(lg.start<log::cat::http, "{t}">(std::string_view()));
  std::optional<http_op> ops[4];
  std::size_t at = 0;
  const auto take = [&](std::size_t n) {
    n = n < size - at ? n : size - at;
    const std::string_view text(reinterpret_cast<const char*>(data + at), n);
    at += n;
    return text;
  };
  while (at < size) {
    const std::uint8_t op = data[at++];
    const std::string_view text = take(op >> 4);
    std::optional<http_op>& slot = ops[op & 3];
    switch ((op >> 2) & 3) {
    case 0:
      if ((op & 0x80) != 0)
        lg.start<log::cat::dns, "{t}">(text).done<"{t}">(text);
      else
        slot.emplace(lg.start<log::cat::http, "{t}">(text));
      break;
    case 1:
      if (slot) {
        // A wait (decision 0244 A4), with a deadline behind or ahead, or its end.
        if ((op & 0xc0) == 0x40)
          slot->wait<"{t}">(clock.at + time::milliseconds(static_cast<int>(op) - 160), text);
        else if ((op & 0xc0) == 0x80)
          slot->waited();
        else
          slot->progress<"{t}">(text);
      }
      lg.info<log::cat::ntp, "{t}">(text);
      break;
    case 2:
      if (slot) {
        if ((op & 0x40) != 0)
          slot->done<"{t}">(text);
        else if ((op & 0x80) != 0)
          slot->failed<"{t}">(text);
        slot.reset(); // cancelled when nothing ended it
      }
      break;
    case 3:
      if ((op & 0x40) != 0)
        lg.refuse(1);
      clock.at = clock.at + time::milliseconds(op);
      lg.drain_some(64);
      sink.paint(clock.at);
      break;
    }
  }
  lg.drain_some(256);
  sink.paint(clock.at + time::seconds(10));
  // Text alone, at any place and scale, on the back buffer.
  canvas::surface s(back, width, height, width);
  canvas::draw_text(s, size > 0 ? data[0] - 128 : 0, size > 1 ? data[1] - 64 : 0,
                    std::string_view(reinterpret_cast<const char*>(data), size), 0xffffff,
                    size > 2 ? data[2] % 5 : 1, size > 3 ? data[3] * 4 : 0);
  for (std::uint32_t y = 0; y <= height; ++y)
    for (std::uint32_t x = y < height ? width : 0; x < stride; ++x)
      for (std::size_t b = 0; b < 4; ++b)
        if (front[(std::size_t{y} * stride + x) * 4 + b] != guard)
          std::abort();
  if (sink.in_flight() > 4 + sink.stats().untracked)
    std::abort();
  return 0;
}
