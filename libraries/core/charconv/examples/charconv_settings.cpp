// A port out of a settings file, and a time of day written with its zeros. No floating point
// gets into this program (the test charconv_integer_only_footprint checks its symbols).
#include <cstdint>
#include <cstdio>
#include <vtr/charconv/integer.hpp>

namespace cc = vtr::charconv;

// guide: port
// The port that the text names, or 0 after saying what is wrong with it.
std::uint16_t port_from(const char* text) {
  const auto port = cc::to_integer<std::uint16_t>(text);
  if (port && *port != 0)
    return *port;
  std::printf("port \"%s\": %s\n", text, port ? "0 is no port" : cc::describe(port.error()));
  return 0;
}
// guide: end

// guide: clock
void print_time_of_day(unsigned seconds) {
  std::printf("%s:%s:%s\n", cc::digits(seconds / 3600 % 24, 2).c_str(),
              cc::digits(seconds / 60 % 60, 2).c_str(), cc::digits(seconds % 60, 2).c_str());
}
// guide: end

int main() {
  for (const char* text : {"8080", "08080", "80x", " 80", "-1", "70000", "0"})
    if (const std::uint16_t port = port_from(text))
      std::printf("listening on %u\n", unsigned{port});
  print_time_of_day(7 * 3600 + 5 * 60 + 9);
}
