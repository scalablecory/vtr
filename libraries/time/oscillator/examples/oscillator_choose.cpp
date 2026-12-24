// Watches two oscillators against the pulses of a GPS receiver, and says which one to use.
// Reads a line for each second: how far each was from the pulse (ps), or `-` for no pulse.
#include <array>
#include <cstdio>
#include <vtr/oscillator/statistics.hpp>

namespace oscillator = vtr::oscillator;

int main() {
  // guide: choose
  // How steady each was over the last 1024 seconds, looked at over 1, 2, 4, ... 64 seconds.
  using steadiness = oscillator::pps_statistics<7, 1024>;
  static steadiness first, second;
  const std::array<const steadiness*, 2> both{&first, &second};
  oscillator::selector best; // changes its mind for one that is 1.2 times better
  constexpr std::size_t over_16_s = 4;

  char line[64];
  for (int now = 0; std::fgets(line, sizeof line, stdin); ++now) {
    long long a, b;
    if (std::sscanf(line, "%lld %lld", &a, &b) == 2) {
      first.push(a);
      second.push(b);
    } else { // no pulse: what comes after it does not continue what was before
      first.gap();
      second.gap();
    }
    const int before = best.current();
    if (const int now_best = best.choose(both, over_16_s); now_best != before)
      std::printf("second %4d: %s\n", now,
                  now_best < 0    ? "cannot tell"
                  : now_best == 0 ? "the first"
                                  : "the second");
  }
  // guide: end
}
