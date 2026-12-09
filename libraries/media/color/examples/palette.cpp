// A small palette tool: a brand color in several spaces, a gradient in Oklch, the
// difference between two swatches, a wide-gamut color mapped into sRGB, and the bytes a
// UEFI GOP framebuffer would take.
#include <cstddef>
#include <cstdio>
#include <span>

#include <vtr/color/color.hpp>

namespace c = vtr::color;

int main() {
  const c::color<c::srgb, double> brand{0.12, 0.47, 0.71};

  const auto ok = c::convert<c::oklch>(brand);
  const auto lab = c::convert<c::lab<c::d50>>(brand, c::bradford{}); // the white change is named
  const auto p3 = c::convert<c::display_p3>(brand);
  std::printf("brand  srgb    %.4f %.4f %.4f\n", brand[0], brand[1], brand[2]);
  std::printf("       oklch   %.4f %.4f %.2f\n", ok[0], ok[1], ok[2]);
  std::printf("       lab D50 %.3f %.3f %.3f\n", lab[0], lab[1], lab[2]);
  std::printf("       p3      %.4f %.4f %.4f\n", p3[0], p3[1], p3[2]);

  // Five steps toward a warm accent, the short way round the hue circle.
  const auto accent = c::convert<c::oklch>(c::color<c::srgb, double>{0.95, 0.55, 0.1});
  for (int i = 0; i <= 4; ++i) {
    const auto step = c::convert<c::srgb>(c::mix(ok, accent, i / 4.0, c::hue_arc::shorter));
    const auto w = c::encode<c::r8g8b8>(c::clip(step));
    std::printf("step %d  #%02x%02x%02x%s\n", i, static_cast<unsigned>(w & 0xff),
                static_cast<unsigned>((w >> 8) & 0xff), static_cast<unsigned>((w >> 16) & 0xff),
                c::in_gamut(step) ? "" : " (clipped)");
  }

  const auto a = c::convert<c::lab<c::d65>>(brand);
  const auto b = c::convert<c::lab<c::d65>>(c::color<c::srgb, double>{0.13, 0.46, 0.73});
  std::printf("CIEDE2000 between two blues: %.3f\n", c::delta_e_2000(a, b));

  const c::color<c::display_p3, double> vivid{0.1, 0.9, 0.2};
  const auto mapped = c::gamut_map<c::srgb>(vivid);
  const auto clipped = c::clip(c::convert<c::srgb>(vivid));
  std::printf("P3 green  mapped %.4f %.4f %.4f  clipped %.4f %.4f %.4f\n", mapped[0], mapped[1],
              mapped[2], clipped[0], clipped[1], clipped[2]);

  std::byte px[4]{};
  c::store<c::b8g8r8x8>(c::encode<c::b8g8r8x8>(brand), std::span<std::byte, 4>(px));
  std::printf("GOP bytes %02x %02x %02x %02x\n", static_cast<unsigned>(px[0]),
              static_cast<unsigned>(px[1]), static_cast<unsigned>(px[2]),
              static_cast<unsigned>(px[3]));
  return 0;
}
