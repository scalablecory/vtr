// Watches two oscillators against the pulses of a GPS receiver, and says which one to use.
// Reads a line for each second: how far each was from the pulse (ps), or `-` for no pulse.
#include <cstdio>
#include <optional>
#include <vtr/oscillator/steadiest.hpp>

using namespace vtr;

int main() {
  // guide: choose
  static oscillator::steadiest<2> best({.over = timebase::s(16)});
  std::optional<std::size_t> before;

  char line[64];
  for (int now = 0; std::fgets(line, sizeof line, stdin); ++now) {
    std::optional<timebase::offset> first, second; // nothing without a pulse
    double a, b;
    if (std::sscanf(line, "%lf %lf", &a, &b) == 2) {
      first = timebase::ahead(timebase::ps(a));
      second = timebase::ahead(timebase::ps(b));
    }
    const auto use = best.add({first, second});
    if (use != before)
      std::printf("second %4d: %s\n", now,
                  !use        ? "cannot tell"
                  : *use == 0 ? "the first"
                              : "the second");
    before = use;
  }
  // guide: end
}
