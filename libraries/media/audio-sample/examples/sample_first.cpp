// Stores a quiet tone in each sample format, and measures what comes back.
#include <cmath>
#include <cstdio>
#include <vector>
#include <vtr/audio_sample/convert.hpp>

using namespace vtr::audio_sample;

int main() {
  std::vector<float> tone(48000); // a second at 48 kHz, a tenth of full scale
  for (int i = 0; i < std::ssize(tone); ++i)
    tone[i] = float(0.1 * std::sin(0.0577 * i));

  const char* names[]{"pcm_u8", "pcm_s16", "pcm_s24", "pcm_s32", "float32", "float64"};
  for (const format f : {format::pcm_u8, format::pcm_s16, format::pcm_s24, format::pcm_s32,
                         format::float32, format::float64}) {
    std::vector<std::byte> stored(tone.size() * bytes_per_sample(f));
    std::vector<float> back(tone.size());
    if (!encode(f, tone, stored) || !decode(f, stored, back))
      return 1;

    double signal = 0, noise = 0;
    for (int i = 0; i < std::ssize(tone); ++i) {
      signal += double(tone[i]) * tone[i];
      noise += std::pow(double(back[i]) - tone[i], 2);
    }
    std::printf("%s  %6zu bytes, ", names[int(f)], stored.size());
    if (noise > 0)
      std::printf("noise %.0f dB below the tone\n", 10 * std::log10(signal / noise));
    else
      std::puts("no noise");
  }
}
