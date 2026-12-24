// Draws the end of a fading tone, as it was and as 8 bits store it, as an SVG picture on a
// card of its own, so that it reads the same on a light page and on a dark one.
#include <array>
#include <cmath>
#include <cstdio>
#include <vtr/audio_sample/convert.hpp>

namespace audio = vtr::audio_sample;

constexpr int points = 560;

void line(const char* color, const std::array<float, points>& sound) {
  std::printf("<polyline fill=\"none\" stroke=\"%s\" stroke-width=\"2\" points=\"", color);
  for (int i = 0; i < points; ++i)
    std::printf("%d,%.1f ", 24 + i, 118 - 2200 * sound[i]);
  std::puts("\"/>");
}

int main() {
  std::array<float, points> tone, stored;
  for (int i = 0; i < points; ++i)
    tone[i] = float(0.035 * std::exp(-0.006 * i) * std::sin(0.1 * i));
  std::array<std::byte, points> bytes;
  if (!audio::encode(audio::format::pcm_u8, tone, bytes) ||
      !audio::decode(audio::format::pcm_u8, bytes, stored))
    return 1;

  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 610 210\" width=\"610\" "
            "font-family=\"sans-serif\" font-size=\"14\" fill=\"#24292f\">\n"
            "<rect width=\"610\" height=\"210\" rx=\"8\" fill=\"#f3f4f6\"/>\n"
            "<path d=\"M24 118H586\" stroke=\"#d0d4d9\"/>");
  line("#257de0", tone);
  line("#f47230", stored);
  std::puts("<path d=\"M250 28h22\" stroke=\"#257de0\" stroke-width=\"3\"/>\n"
            "<text x=\"280\" y=\"33\">a tone fading out</text>\n"
            "<path d=\"M410 28h22\" stroke=\"#f47230\" stroke-width=\"3\"/>\n"
            "<text x=\"440\" y=\"33\">what 8 bits keep of it</text>\n"
            "</svg>");
}
