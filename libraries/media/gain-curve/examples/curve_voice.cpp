// Evens out a recording of someone who whispers, talks and shouts: one gain for each tenth
// of a second. Silence needs no line of its own.
#include <cmath>
#include <cstdio>
#include <vector>
#include <vtr/gain_curve/leveler.hpp>

namespace curve = vtr::gain_curve;

double level_db(const std::vector<float>& block) {
  double sum = 0;
  for (const float sample : block)
    sum += double(sample) * sample;
  return 10 * std::log10(sum / double(block.size())); // minus infinity for silence
}

int main() {
  // guide: prepare
  const auto voice =
      curve::leveler::prepare({.threshold_db = -40, .ratio = 3, .knee_db = 10, .makeup_db = 18});
  if (!voice) {
    std::printf("%s\n", describe(voice.error()));
    return 1;
  }
  // guide: end
  std::puts("              before     after");
  const struct {
    const char* name;
    double loudness;
  } parts[]{{"a pause", 0}, {"a whisper", 0.005}, {"talking", 0.06}, {"a shout", 0.9}};
  for (const auto& part : parts) {
    std::vector<float> block(4800);
    for (int i = 0; i < std::ssize(block); ++i)
      block[i] = float(part.loudness * std::sin(0.03 * i));
    // guide: even_out
    const double before = level_db(block);
    const double factor = voice->gain(before);
    for (float& sample : block)
      sample *= float(factor);
    // guide: end
    std::printf("%-10s %6.0f dB %6.0f dB\n", part.name, before, level_db(block));
  }
}
