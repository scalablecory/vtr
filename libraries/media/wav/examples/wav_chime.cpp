// Writes chime.wav: three bell notes, ready to play.
#include <cmath>
#include <cstdio>
#include <numbers>
#include <vtr/wav/file.hpp>

namespace wav = vtr::wav;

int main() {
  wav::sound chime(wav::mono(48000), 2); // two seconds of silence
  std::size_t start = 0;
  for (const double pitch : {523.25, 659.25, 783.99}) { // C, E, G
    for (std::size_t i = start; i < chime.samples.size(); ++i) {
      const double t = double(i - start) / chime.rate;
      chime.samples[i] +=
          float(0.3 * std::sin(2 * std::numbers::pi * pitch * t) * std::exp(-4 * t));
    }
    start += 9600; // the next note, 0.2 seconds later
  }

  if (const auto saved = wav::save("chime.wav", chime); !saved) {
    std::printf("chime.wav: %s\n", describe(saved.error()));
    return 1;
  }
  std::puts("chime.wav: 2 seconds");
}
