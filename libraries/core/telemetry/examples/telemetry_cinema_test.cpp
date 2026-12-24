// Tests that the ticket office reports what it did, without reading any text.
#include "cinema.hpp"

#include <cstdio>
#include <span>
#include <string_view>

// guide: test
// The value that `part` reports under this name.
std::uint64_t reported(const auto& part, std::string_view name) {
  std::uint64_t found = 0;
  auto look = [&](std::string_view, std::span<const vtr::telemetry::metric> numbers) {
    for (const auto& number : numbers)
      if (number.name == name)
        found = number.value;
  };
  part.report(look);
  return found;
}

int main() {
  ticket_office office;
  office.sell(79);
  office.sell(2); // one seat is left
  const bool right = reported(office, "sold") == 79 && reported(office, "refused") == 1 &&
                     reported(office, "free_seats") == 1;
  std::printf("the numbers are %s\n", right ? "right" : "wrong");
}
// guide: end
