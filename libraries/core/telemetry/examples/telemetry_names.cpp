// What becomes of a name that a line cannot hold.
#include <cstdio>
#include <string>
#include <vtr/telemetry/counters.hpp>

using namespace vtr::telemetry;

int main() {
  std::string page;
  // guide: names
  const std::string film = "The very long " + std::string(120, 'o') + "h";
  text(page)("screen.1", counter("sold", 7), counter("Sold today!", 7), counter(film, 7));
  // guide: end
  std::fputs(page.c_str(), stdout);
}
