// The program's log on the screen, painted by a task of its own at most 20 times a second.
// The time here is simulated, so that the output is always the same.
#include <cstdio>
#include <string>
#include <vector>
#include <vtr/exec/executor.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/text_grid/log_sink.hpp>

namespace tg = vtr::text_grid;
namespace log = vtr::log;

struct simulated_clock {
  vtr::time::instant at{};
  vtr::time::instant now() const noexcept { return at; }
};

// guide: status
struct uptime {
  void refresh(tg::log_sink& screen, vtr::time::instant now) noexcept {
    char text[40];
    std::snprintf(text, sizeof text, " oven  up %d s", int(now.ns / 1'000'000'000));
    screen.status(text);
  }
};
// guide: end

// guide: text
// A row of the screen as plain text. Row 0 is the status line.
std::string row_text(const tg::grid& screen, unsigned row) {
  std::string text;
  for (unsigned column = 0; column < screen.layout().columns; ++column) {
    const char32_t c = tg::font_8x16::code_points[screen.at(row, column).glyph];
    text += c < 128 ? char(c) : '?'; // enough to look for words
  }
  return text.substr(0, text.find_last_not_of(' ') + 1);
}
// guide: end

int main() {
  std::vector<std::byte> pixels(480 * 128 * 4);
  const tg::framebuffer_view view{pixels.data(), 480, 128, 480, tg::bgrx_8888};
  std::vector<tg::cell> cells(tg::cells_needed(view));
  tg::grid screen(view, cells);

  simulated_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  // guide: task
  tg::log_sink sink(screen, {});
  using to_screen = log::sinks<tg::log_sink&>;
  log::logger<log::config, to_screen> logger{vtr::time::clock_ref(clock), to_screen(sink)};
  uptime status;
  vtr::io::cancel_source stop;
  executor.spawn(tg::paint(sink, executor, status, stop.token()), "paint");
  // guide: end

  const auto run = [&](int milliseconds) {
    for (int i = 0; i < milliseconds; ++i) {
      clock.at += vtr::time::milliseconds(1);
      executor.fire_timers();
      executor.run_ready(100);
    }
  };
  run(2100);
  // guide: log
  logger.info<log::cat::app, "heating to {degrees} C">(220);
  logger.warning<log::cat::app, "the door is open">();
  logger.drain_some(8);
  // guide: end
  run(500);

  for (unsigned row = 0; row < 3; ++row)
    std::printf("%s\n", row_text(screen, row).c_str());

  const auto before = screen.stats().paints;
  for (int line = 0; line < 1000; ++line) { // a line each millisecond
    logger.info<log::cat::app, "line {line}">(line);
    logger.drain_some(8);
    run(1);
  }
  std::printf("1000 lines in a second: painted %d times\n", int(screen.stats().paints - before));

  stop.request_cancel();
  run(100);
}
