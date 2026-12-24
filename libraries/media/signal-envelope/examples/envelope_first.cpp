// A level meter's needle: it jumps up with the sound and sinks back slowly.
#include <cmath>
#include <cstdio>
#include <vtr/signal_envelope/envelope.hpp>

using namespace vtr::signal_envelope;

int main() {
  const double rate = 8000; // samples a second
  const auto rise = smoothing::prepare(rate, 0.01), fall = smoothing::prepare(rate, 0.15);
  if (!rise || !fall)
    return 1;

  power_state needle; // at rest
  for (int i = 1; i <= 5600; ++i) {
    const bool playing = i > 800 && i <= 2400;
    const double sample = playing ? std::sin(0.4 * i) : 0;
    const double power = sample * sample;

    const auto next = evaluate(power > needle.value ? *rise : *fall, needle, power);
    if (!next)
      return 1;
    needle = *next;
    if (i % 400 == 0) // twenty times a second
      std::printf("%4.2f s |%.*s\n", i / rate, int(40 * std::sqrt(needle.value)),
                  "########################################");
  }
}
