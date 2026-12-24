// Evens out a recording of someone who whispers, talks and shouts: one gain for each tenth
// of a second.
#include <cmath>
#include <cstdio>
#include <span>
#include <vector>
#include <vtr/gain_curve/compression.hpp>

namespace curve = vtr::gain_curve;

double level_db(std::span<const float> block) {
  double sum = 0;
  for (const float sample : block)
    sum += double(sample) * sample;
  return 10 * std::log10(sum / double(block.size()) + 1e-12); // -120 dB for silence
}

// guide: even_out
// Loud blocks come down along the curve, then everything goes up by `makeup_db`.
bool even_out(std::span<float> block, const curve::prepared_compression& c, double makeup_db) {
  const auto cut = c.reduction(level_db(block));
  const auto gain = cut ? curve::linear(-*cut) : cut;
  if (!gain)
    return false; // the block holds a sample that is infinite or not a number
  for (float& sample : block)
    sample *= float(*gain * std::pow(10, makeup_db / 20));
  return true;
}
// guide: end

int main() {
  // guide: prepare
  const auto voice = curve::prepared_compression::prepare(
      {.threshold_db = -40, .ratio = 3, .knee_db = 10, .range_db = 40});
  if (!voice) {
    std::puts("these settings make no curve");
    return 1;
  }
  // guide: end

  std::puts("            before    after");
  const struct {
    const char* name;
    double loudness;
  } parts[]{{"a pause", 0}, {"a whisper", 0.005}, {"talking", 0.06}, {"a shout", 0.9}};
  for (const auto& part : parts) {
    std::vector<float> block(4800);
    for (int i = 0; i < std::ssize(block); ++i)
      block[i] = float(part.loudness * std::sin(0.03 * i));
    const double before = level_db(block);
    if (!even_out(block, *voice, 18))
      return 1;
    std::printf("%-10s %5.0f dB %5.0f dB\n", part.name, before, level_db(block));
  }
}
