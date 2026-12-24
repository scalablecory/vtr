// A small display on a slow wire: 16 bits a pixel, and only what has changed is sent.
#include <algorithm>
#include <cstdio>
#include <span>
#include <vector>
#include <vtr/text_grid/grid.hpp>

namespace tg = vtr::text_grid;

// Stands for the display: counts what the wire carries.
struct wire {
  std::size_t bytes = 0;
  void send(std::uint32_t /*first line*/, std::span<const std::byte> pixels) {
    bytes += pixels.size();
  }
};

int main() {
  // guide: format
  // 320 by 240 pixels: 5 bits of red, 6 of green, 5 of blue.
  constexpr tg::pixel_format rgb_565{0xf800, 0x07e0, 0x001f, 2};
  constexpr std::uint32_t width = 320, height = 240, line_bytes = width * 2;
  std::vector<std::byte> pixels(height * line_bytes);
  const tg::framebuffer_view view{pixels.data(), width, height, width, rgb_565};
  // guide: end
  std::vector<tg::cell> cells(tg::cells_needed(view));
  tg::grid screen(view, cells);

  // guide: send
  wire display;
  std::vector<std::byte> shown(pixels.size()); // what the display has now
  const auto update = [&] {
    screen.paint();
    for (std::uint32_t line = 0; line < height; line += 16) { // a row of text is 16 lines high
      const auto count = std::min(16u, height - line) * line_bytes;
      const auto now = std::span(pixels).subspan(line * line_bytes, count);
      const auto old = std::span(shown).subspan(line * line_bytes, count);
      if (!std::ranges::equal(now, old)) {
        display.send(line, now);
        std::ranges::copy(now, old.begin());
      }
    }
  };
  // guide: end

  const auto step = [&](const char* what) {
    const auto before = display.bytes;
    update();
    std::printf("%-18s %6zu bytes\n", what, display.bytes - before);
  };
  screen.status("oven", {tg::color::black, tg::color::bright_yellow});
  screen.write("heating to 220 °C\n", {});
  step("the first time");
  screen.status("oven  180 °C", {tg::color::black, tg::color::bright_yellow});
  step("a new temperature");
  screen.write("220 °C reached\n", {tg::color::bright_green});
  step("a new line");
  step("nothing new");
}
