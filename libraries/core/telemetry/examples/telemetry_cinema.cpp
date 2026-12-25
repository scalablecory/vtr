// One page with the numbers of the whole cinema, as a web server would send it.
#include "cinema.hpp"

#include <cstdio>
#include <string>

// guide: page
std::string write_page(const ticket_office& office, const popcorn_stand& stand) {
  std::string page;
  telemetry::report(telemetry::text(page), office, stand);
  return page;
}

int main() {
  ticket_office office;
  popcorn_stand stand;
  for (const auto family : {2u, 5u, 4u, 70u}) {
    office.sell(family);
    stand.arrive();
  }
  for (const auto seconds : {20u, 45u, 400u})
    stand.serve(seconds);

  std::fputs(write_page(office, stand).c_str(), stdout);
}
// guide: end
