// From the bass alone to the treble alone, and how loud the middle of the fade is.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <span>
#include <vector>
#include <vtr/audio_transition/switcher.hpp>
#include <vtr/filter_design/named.hpp>

namespace change = vtr::audio_transition;

// The loudness in the middle of the fade against that before it, in dB.
template <change::shape Shape>
double middle() {
  const auto bass = vtr::filter_design::low_pass(48000, {.hz = 700}),
             treble = vtr::filter_design::high_pass(48000, {.hz = 700});
  if (!bass || !treble)
    return NAN;
  std::vector<float> sound(3 * 48000);
  for (int i = 0; i < std::ssize(sound); ++i)
    sound[i] = float(0.3 * std::sin(6.283185307 * 100 * i / 48000) +
                     0.3 * std::sin(6.283185307 * 5000 * i / 48000));
  const auto second = [&](int n) { return std::span(sound).subspan(n * 48000, 48000); };

  // guide: shape
  // Two seconds of fade, after a tenth of a second for the filter to settle.
  change::switcher<1, 1, Shape> radio(
      {.change = {.fade_frames = 2 * 48000 + 1, .warmup_frames = 4800}});
  // guide: end
  if (!radio.play({*bass}) || !radio.process(second(0)) || !radio.play({*treble}) ||
      !radio.process(std::span(sound).subspan(48000)))
    return NAN;
  const auto power = [](std::span<const float> part) {
    double sum = 0;
    for (const float sample : part)
      sum += double(sample) * sample;
    return sum / double(part.size());
  };
  const auto half_way = std::span(sound).subspan(48000 + 4800 + 48000 - 480, 960);
  return 10 * std::log10(power(half_way) / power(second(0).last(960)));
}

int main() {
  std::printf("half way, straight:    %4.1f dB\n", middle<change::shape::linear>());
  std::printf("half way, equal power: %4.1f dB\n", std::fabs(middle<change::shape::equal_power>()));
}
