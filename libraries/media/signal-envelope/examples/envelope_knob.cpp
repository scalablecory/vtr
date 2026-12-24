// Turns the volume down while a tone plays: at once, and gliding.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <vector>
#include <vtr/signal_envelope/envelope.hpp>

namespace envelope = vtr::signal_envelope;

// The largest jump from one sample to the next: a big one is heard as a click.
double largest_step(const std::vector<float>& sound) {
  double step = 0;
  for (int i = 1; i < std::ssize(sound); ++i)
    step = std::max(step, std::fabs(double(sound[i]) - sound[i - 1]));
  return step;
}

int main() {
  std::vector<float> tone(48000), sharp(48000), soft(48000);
  for (int i = 0; i < std::ssize(tone); ++i)
    tone[i] = float(std::cos(2 * std::numbers::pi * 96 * i / 48000));
  const auto knob = [](int i) { return i < 24000 ? 1.0 : 0.1; }; // someone turns it

  // guide: knob
  const auto glide = envelope::smoothing::prepare(48000, 0.005); // 5 ms
  if (!glide)
    return 1;
  double volume = knob(0);
  for (int i = 0; i < std::ssize(tone); ++i) {
    volume = smooth(*glide, volume, knob(i)).value_or(volume);
    soft[i] = float(tone[i] * volume);
    sharp[i] = float(tone[i] * knob(i)); // for comparison
  }
  // guide: end

  std::printf("the tone itself  %.3f\n", largest_step(tone));
  std::printf("turned at once   %.3f\n", largest_step(sharp));
  std::printf("gliding          %.3f, and down to %.3f\n", largest_step(soft), volume);
}
