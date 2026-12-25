// A number written down and read again: with 15 digits, with 17, and as the shortest text
// that is still the same number.
#include <cstdio>
#include <vtr/charconv/floating.hpp>

namespace cc = vtr::charconv;

void again(const char* how, const char* text, double value) {
  std::printf("%-9s %-22s %s\n", how, text,
              cc::to_double(text) == value ? "the same" : "ANOTHER NUMBER");
}

void show(double value) {
  char fifteen[40], seventeen[40];
  std::snprintf(fifteen, sizeof fifteen, "%.15g", value);
  std::snprintf(seventeen, sizeof seventeen, "%.17g", value);
  again("15 digits", fifteen, value);
  again("17 digits", seventeen, value);
  again("shortest", cc::shortest(value).c_str(), value);
}

int main() {
  show(0.1);
  show(0.1 + 0.2);

  // guide: float
  const float gain = 0.1f;
  std::printf("a float   %s\n", cc::shortest(gain).c_str());
  std::printf("a double  %s\n", cc::shortest(double{gain}).c_str()); // the same number
  // guide: end
}
