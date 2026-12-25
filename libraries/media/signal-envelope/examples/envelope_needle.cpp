// The needle of a tape recorder, and the beats of a drum, over blocks of stereo.
#include <array>
#include <cmath>
#include <cstdio>
#include <vtr/signal_envelope/follower.hpp>

namespace envelope = vtr::signal_envelope;

int main() {
  const double rate = 48000;
  envelope::follower needle(rate, {.rise_seconds = 0.3, .fall_seconds = 0.3});
  envelope::follower now(rate, {.rise_seconds = 0.002, .fall_seconds = 0.05});
  envelope::follower lately(rate, {.rise_seconds = 0.2, .fall_seconds = 0.4});

  int beats = 0;
  bool loud = false;
  std::array<float, 2 * 480> block;
  for (int n = 0; n < 400; ++n) {
    for (std::size_t i = 0; i < block.size(); ++i) {
      const double t = std::fmod(double(n * 480 + i / 2) / rate, 0.5); // two a second
      block[i] = float(0.7 * std::exp(-20 * t) * std::sin(400 * t));
    }
    // guide: follow
    needle.follow(block, 2); // two channels, the louder one counts
    now.follow(block, 2);
    lately.follow(block, 2);
    const bool hit = now.level_db() > lately.level_db() + 6;
    beats += hit && !loud;
    loud = hit;
    // guide: end
    if (n % 100 == 99)
      std::printf("needle %5.1f dB\n", needle.level_db());
  }
  std::printf("%d beats in 4 seconds\n", beats);
}
