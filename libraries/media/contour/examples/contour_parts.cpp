// Only the three filters of Contour, in a cascade with memory of the program's own: for a
// program that has no room for a chain.
#include <array>
#include <cmath>
#include <cstdio>
#include <vtr/audio_process/cascade.hpp>
#include <vtr/contour/model.hpp>

namespace process = vtr::audio_process;

int main() {
  const int rate = 48000;
  // guide: parts
  const auto filters = vtr::contour::prepare(rate, {.bass = 0.8});
  if (!filters)
    return 1;

  process::cascade contour;
  process::workspace<3, 2> memory; // three filters, in stereo
  if (!contour.bind(*filters, 2, memory))
    return 1;
  // guide: end

  std::array<float, 2 * 480> block;
  double loudest = 0;
  for (int count = 0; count < 100; ++count) {
    for (int i = 0; i < 480; ++i)
      block[2 * i] = block[2 * i + 1] = float(0.1 * std::sin(377.0 * (count * 480 + i) / rate));
    if (contour.process(block, block).why == process::reason::failed)
      return 1;
    if (count >= 50) // it has settled
      for (const float sample : block)
        loudest = std::max(loudest, std::fabs(double(sample)));
  }
  std::printf("60 Hz is %.1f dB louder\n", 20 * std::log10(loudest / 0.1));
}
