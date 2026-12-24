// Finds the beats in a drum loop, and from them the tempo.
#include <cmath>
#include <cstdio>
#include <vector>
#include <vtr/signal_envelope/envelope.hpp>

namespace envelope = vtr::signal_envelope;

// Eight beats, 125 a minute, over a hum; every second one is softer.
std::vector<float> drum_loop(double rate) {
  std::vector<float> sound(std::size_t(rate * 0.48 * 8));
  for (int i = 0; i < std::ssize(sound); ++i) {
    const double t = i / rate, beat = std::fmod(t, 0.48);
    const double strength = int(t / 0.48) % 2 ? 0.4 : 0.9;
    const double drum =
        std::exp(-12 * beat) * std::sin(400 * beat + 25 * (1 - std::exp(-30 * beat)));
    sound[i] = float(strength * drum + 0.02 * std::sin(700 * t));
  }
  return sound;
}

int main() {
  const double rate = 48000;
  const auto sound = drum_loop(rate);
  std::vector<double> beats; // in seconds

  // guide: beats
  // A beat: the last few milliseconds are much louder than the last few tenths of a second.
  const auto now = envelope::smoothing::prepare(rate, 0.005);
  const auto lately = envelope::smoothing::prepare(rate, 0.3);
  if (!now || !lately)
    return 1;
  envelope::power_state fast, slow;
  for (int i = 0; i < std::ssize(sound); ++i) {
    const double power = double(sound[i]) * sound[i];
    const auto f = evaluate(*now, fast, power), s = evaluate(*lately, slow, power);
    if (!f || !s)
      return 1;
    fast = *f;
    slow = *s;
    const bool loud = fast.value > 3 * slow.value + 0.001;        // 0.001: not the hum
    if (loud && (beats.empty() || i / rate > beats.back() + 0.1)) // one beat, not its echoes
      beats.push_back(i / rate);
  }
  // guide: end

  if (beats.size() < 2)
    return 1;
  for (const double& beat : beats)
    std::printf("%.2f%c", beat, &beat == &beats.back() ? '\n' : ' ');
  std::printf("%.0f beats a minute\n",
              60 * double(beats.size() - 1) / (beats.back() - beats.front()));
}
