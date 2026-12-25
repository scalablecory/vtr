// A level meter's needle: it jumps up with the sound and sinks back slowly.
#include <cmath>
#include <cstdio>
#include <vtr/signal_envelope/follower.hpp>

int main() {
  const double rate = 8000; // samples a second
  vtr::signal_envelope::follower needle(rate, {.rise_seconds = 0.005, .fall_seconds = 0.15});
  for (int i = 1; i <= 5600; ++i) {
    const bool playing = i > 800 && i <= 2400;
    needle.follow(playing ? std::sin(0.4 * i) : 0);
    if (i % 400 == 0) // twenty times a second
      std::printf("%4.2f s |%.*s\n", i / rate, int(40 * needle.level()),
                  "########################################");
  }
}
