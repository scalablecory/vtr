// A cinema's ticket office counts what it does, and prints it.
#include <cstdint>
#include <cstdio>
#include <string>
#include <vtr/telemetry/counters.hpp>

using namespace vtr::telemetry;

int main() {
  std::uint64_t sold = 0, refused = 0, free_seats = 80;
  for (int visitor = 1; visitor <= 100; ++visitor)
    if (free_seats == 0) {
      ++refused;
    } else {
      ++sold;
      --free_seats;
    }

  std::string page;
  text(page)("tickets", counter("sold", sold), counter("refused", refused),
             gauge("free_seats", free_seats));
  std::fputs(page.c_str(), stdout);
}
