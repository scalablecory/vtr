// A number written down and read again: with 15 digits, with 17, and as the shortest text
// that is still the same number.
#include <cstdio>
#include <string_view>
#include <vtr/charconv/floating.hpp>

namespace cc = vtr::charconv;

void again(const char* how, std::string_view text, double value) {
  std::printf("%-9s %-22.*s %s\n", how, static_cast<int>(text.size()), text.data(),
              cc::to_double(text) == value ? "the same" : "ANOTHER NUMBER");
}

void show(double value) {
  char fifteen[40], seventeen[40];
  std::snprintf(fifteen, sizeof fifteen, "%.15g", value);
  std::snprintf(seventeen, sizeof seventeen, "%.17g", value);
  again("15 digits", fifteen, value);
  again("17 digits", seventeen, value);
  // guide: shortest
  char text[cc::max_double_chars];
  const std::string_view shortest(text, cc::format_double(value, text));
  // guide: end
  again("shortest", shortest, value);
}

int main() {
  show(0.1);
  show(0.1 + 0.2);
}
