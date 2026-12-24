// What becomes of a name that a line cannot hold.
#include <cstdio>
#include <string>
#include <string_view>
#include <vtr/telemetry/counters.hpp>

namespace telemetry = vtr::telemetry;

void to_screen(void*, std::string_view line) noexcept {
  std::fwrite(line.data(), 1, line.size(), stdout);
}

int main() {
  // guide: names
  const std::string film = "The very long " + std::string(120, 'o') + "h";
  const telemetry::metric numbers[] = {{"sold", 7}, {"Sold today!", 7}, {film, 7}};
  telemetry::dump("screen.1", numbers, to_screen, nullptr);
  // guide: end
}
