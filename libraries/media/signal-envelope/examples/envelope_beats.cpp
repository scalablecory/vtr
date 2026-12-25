// Finds the beats in a drum loop, and from them the tempo.
#include <cmath>
#include <cstdio>
#include <vector>
#include <vtr/signal_envelope/follower.hpp>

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
  envelope::follower now(rate, {.rise_seconds = 0.005, .fall_seconds = 0.005});
  envelope::follower lately(rate, {.rise_seconds = 0.3, .fall_seconds = 0.3});
  for (int i = 0; i < std::ssize(sound); ++i) {
    const double fast = now.follow(sound[i]), slow = lately.follow(sound[i]);
    const bool loud = fast > 2 * slow + 0.03;                     // 0.03: not the hum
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
