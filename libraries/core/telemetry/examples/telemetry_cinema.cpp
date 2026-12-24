// One page with the numbers of the whole cinema, as a web server would send it.
#include "cinema.hpp"

#include <cstdio>
#include <string>

namespace telemetry = vtr::telemetry;

// guide: page
void add_to_page(void* page, std::string_view line) noexcept {
  static_cast<std::string*>(page)->append(line);
}

std::string status_page(const ticket_office& office, const popcorn_stand& stand) {
  std::string page;
  telemetry::report(
      telemetry::text_emitter{add_to_page, &page}, // how to write a number
      [&](auto& emit) { office.report(emit); },    // and who has some
      [&](auto& emit) { stand.report(emit); });
  return page;
}
// guide: end

int main() {
  ticket_office office;
  popcorn_stand stand;
  for (const int family : {2, 5, 4, 70}) {
    office.sell(static_cast<std::uint64_t>(family));
    stand.arrive();
  }
  stand.serve();
  std::printf("%s", status_page(office, stand).c_str());
}
