// Only the four filters of Contour, in a cascade with memory of the program's own: for a
// program that has no room for a chain, or wants the resistances of the circuit.
#include <array>
#include <cmath>
#include <cstdio>
#include <vtr/audio_process/cascade.hpp>
#include <vtr/contour/enhancer.hpp>

namespace process = vtr::audio_process;

int main() {
  const int rate = 48000;
  // guide: parts
  const auto knobs = vtr::contour::knobs_for(rate, 5, 4); // dB of bass, of treble
  if (!knobs)
    return 1;
  const auto filters = vtr::contour::prepare(rate, *knobs);
  if (!filters)
    return 1;

  process::cascade contour;
  process::workspace<4, 2> memory; // four filters, in stereo
  // All of the effect, and 10 times as loud: the filters take 20 dB away.
  if (!contour.bind(*filters, 2, memory, 1, 10))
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
  std::printf("knobs at %.4f and %.4f: 60 Hz is %.1f dB louder\n", knobs->bass, knobs->treble,
              20 * std::log10(loudest / 0.1));
}
