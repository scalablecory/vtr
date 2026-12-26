// Watches two oscillators against the pulses of a GPS receiver, and says which one to use.
// Reads a line for each second: how far each was from the pulse (ps), or `-` for no pulse.
#include <cstdio>
#include <optional>
#include <string_view>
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
    char more;
    if (std::sscanf(line, "%lf %lf %c", &a, &b, &more) == 2) {
      first = timebase::ahead(timebase::ps(a));
      second = timebase::ahead(timebase::ps(b));
    } else if (const std::string_view no(line); no != "-\n" && no != "-") { // "1,5 2,5", say
      std::printf("second %4d: neither two numbers nor -\n", now);
      return 1;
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
  if (!before)
    std::puts("at the end: cannot tell");
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("the choice"), 1;
}
