// A heat scale for a panel with its own primaries, worked out by the compiler: the program
// holds the finished pixels and does no color math when it runs.
#include <array>
#include <cstdint>
#include <cstdio>
#include <vtr/color/color.hpp>

using namespace vtr::color;

// guide: panel
// From the panel's data sheet.
struct panel_definition {
  static constexpr chromaticity red{0.62, 0.34}, green{0.32, 0.58}, blue{0.155, 0.07};
  using white = d65;
  using transfer = gamma_transfer<2.2>;
};
using panel = rgb<panel_definition>;
// guide: end

// guide: scale
constexpr auto heat = [] {
  const color<oklab> cold = convert<oklab>(color<srgb>{0.1f, 0.2f, 0.6f});
  const color<oklab> hot = convert<oklab>(color<srgb>{1, 0.8f, 0.3f});
  std::array<std::uint16_t, 8> pixels{};
  for (unsigned i = 0; i < pixels.size(); ++i)
    pixels[i] = encode<r5g6b5>(gamut_map<panel>(mix(cold, hot, i / 7.0)));
  return pixels;
}();
// guide: end

int main() {
  for (const unsigned pixel : heat)
    std::printf(" %04x", pixel);
  std::puts("");
}
