// Writes contour.wav: a drum, a bass and a cymbal, first as they are, then through Contour.
#include <array>
#include <cmath>
#include <cstdio>
#include <random>
#include <span>
#include <vector>
#include <vtr/audio_process/cascade.hpp>
#include <vtr/audio_sample/convert.hpp>
#include <vtr/contour/model.hpp>
#include <vtr/wav/wav.hpp>

namespace audio = vtr::audio_process;

constexpr int rate = 48000; // samples a second

std::vector<float> band() {
  std::vector<float> sound(4 * rate);
  std::minstd_rand random;
  double last = 0;
  for (int i = 0; i < std::ssize(sound); ++i) {
    const double t = double(i) / rate;
    const double beat = std::fmod(t, 0.5), tick = std::fmod(t, 0.25);
    const double noise = double(random() % 2001) / 1000 - 1;
    const double drum = std::exp(-9 * beat) * std::sin(310 * beat - 25 * std::exp(-30 * beat));
    const double bass = std::sin(6.2832 * (t < 2 ? 55 : 65.4) * t);
    const double chord = std::sin(2764 * t) + std::sin(3484 * t) + std::sin(4142 * t);
    sound[i] = float(0.2 * drum + 0.08 * bass + 0.04 * chord +
                     0.08 * std::exp(-40 * tick) * (noise - last));
    last = noise;
  }
  return sound;
}

bool save(const char* name, std::span<const float> sound) {
  const vtr::wav::description format{.channels = 1, .sample_rate = rate};
  const auto header = vtr::wav::header_bytes(format);
  std::vector<std::byte> bytes(header + sound.size() * format.frame_bytes());
  if (!vtr::wav::write_header(format, sound.size(), bytes) ||
      !vtr::audio_sample::encode(format.encoding, sound, std::span(bytes).subspan(header),
                                 vtr::audio_sample::clipping::hard))
    return false;
  std::FILE* file = std::fopen(name, "wb");
  const bool written = file && std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
  return file && std::fclose(file) == 0 && written;
}

int main() {
  const auto filters = vtr::contour::prepare(rate, {.bass = 0.3, .treble = 0.02});
  if (!filters)
    return 1;
  audio::cascade contour;
  std::array<audio::section_state, 4> states; // four filters, one channel
  std::array<double, 1> scratch;
  if (!contour.bind(*filters, 1, {states, scratch}, 1, 10)) // the filters take 20 dB away
    return 1;

  auto sound = band();
  std::vector<float> better(sound.size());
  if (contour.process(sound, better).why == audio::reason::failed)
    return 1;
  sound.insert(sound.end(), better.begin(), better.end());
  if (!save("contour.wav", sound))
    return 1;
  std::puts("contour.wav: 8 seconds, the last 4 through Contour");
}
