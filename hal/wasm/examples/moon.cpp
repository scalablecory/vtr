// A moon under a light that the page moves: numbers go in, a picture comes out. The page is
// moon.html.
#include <algorithm>
#include <cstdint>
#include <vtr/fmath/sqrt.hpp>
#include <vtr/wasm/module.hpp>

// guide: draw
constexpr int side = 128;
constinit std::uint8_t pixels[side * side * 4]; // red, green, blue, opacity

// The light comes from (light_x, 0, light_z), a direction of length 1.
VTR_WASM_EXPORT(draw_moon)
const std::uint8_t* draw_moon(double light_x, double light_z) {
  std::uint8_t* out = pixels;
  for (int row = 0; row < side; ++row)
    for (int column = 0; column < side; ++column) {
      const double x = (column + 0.5) * 2 / side - 1, y = (row + 0.5) * 2 / side - 1;
      const double depth = 1 - x * x - y * y; // below 0: beside the moon
      const double lit = depth < 0 ? 0 : x * light_x + vtr::fmath::sqrt(depth) * light_z;
      const auto gray = static_cast<std::uint8_t>(20 + 235 * std::clamp(lit, 0.0, 1.0));
      out = std::fill_n(out, 3, gray);
      *out++ = depth < 0 ? 0 : 255;
    }
  return pixels;
}
// guide: end
