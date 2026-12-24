// A cinema's ticket office counts what it does, and prints it.
#include <cstdint>
#include <cstdio>
#include <string_view>
#include <vtr/telemetry/counters.hpp>

namespace telemetry = vtr::telemetry;

// Where the lines go. The first argument is whatever you gave to dump, here nothing.
void to_screen(void*, std::string_view line) noexcept {
  std::fwrite(line.data(), 1, line.size(), stdout);
}

int main() {
  std::uint64_t sold = 0;
  std::uint64_t refused = 0;
  std::uint64_t free_seats = 80;
  for (int visitor = 1; visitor <= 100; ++visitor) {
    if (free_seats == 0) {
      ++refused;
      continue;
    }
    ++sold;
    --free_seats;
  }

  const telemetry::metric office[] = {
      {"sold", sold}, {"refused", refused}, telemetry::gauge("free_seats", free_seats)};
  telemetry::dump("tickets", office, to_screen, nullptr);
}
