// Screens that cannot hold a grid, and characters that the font does not have.
#include <cstdio>
#include <vector>
#include <vtr/text_grid/grid.hpp>

namespace tg = vtr::text_grid;

int main() {
  std::vector<std::byte> pixels(640 * 480 * 4);
  std::vector<tg::cell> cells(100);
  // guide: screens
  const auto try_screen = [&](std::uint32_t width, std::uint32_t height) {
    const tg::framebuffer_view view{pixels.data(), width, height, width, tg::bgrx_8888};
    try {
      tg::grid screen(view, cells); // room for 100 characters
      std::printf("%u by %u: fine\n", width, height);
    } catch (const vtr::invalid_argument& e) {
      std::printf("%u by %u: %s\n", width, height, e.what());
    }
  };
  try_screen(160, 80);
  try_screen(40, 40);
  try_screen(640, 480);
  // guide: end

  const tg::framebuffer_view view{pixels.data(), 160, 80, 160, tg::bgrx_8888};
  tg::grid screen(view, cells);
  // guide: text
  screen.write("Zürich 21 °C ✓", {});
  std::printf("%d characters are not in the font\n", int(screen.stats().replaced));
  // guide: end
}
