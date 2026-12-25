// Tests that the ticket office reports what it did, without reading any text.
#include "cinema.hpp"

#include <cstdio>
#include <span>
#include <string_view>

// guide: test
// Whether `part` reports this number in this group: its name, its kind and its value.
bool reports(const auto& part, std::string_view group, const telemetry::metric& wanted) {
  bool found = false;
  const auto look = [&](std::string_view in, std::span<const telemetry::metric> numbers) {
    for (const auto& number : numbers)
      found = found || (in == group && number == wanted);
  };
  telemetry::report(look, part);
  return found;
}

int main() {
  ticket_office office;
  office.sell(79);
  office.sell(2); // one seat is left
  const bool right = reports(office, "tickets", counter("sold", 79)) &&
                     reports(office, "tickets", counter("refused", 1)) &&
                     reports(office, "tickets", gauge("free_seats", 1)) &&
                     reports(popcorn_stand{}, "popcorn", gauge("freezer_celsius", -18));
  std::printf("the numbers are %s\n", right ? "right" : "wrong");
}
// guide: end
