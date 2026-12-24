// One page with the numbers of the whole cinema, as a web server would send it.
#include "cinema.hpp"

#include <array>
#include <cstdio>
#include <string_view>

namespace telemetry = vtr::telemetry;

// guide: page
struct status_page {
  std::array<char, 4096> text;
  std::size_t length = 0;
  int left_out = 0; // lines that did not fit
};

void add_to_page(void* to, std::string_view line) noexcept {
  auto& page = *static_cast<status_page*>(to);
  if (line.size() > page.text.size() - page.length) {
    ++page.left_out;
    return;
  }
  std::ranges::copy(line, page.text.begin() + static_cast<std::ptrdiff_t>(page.length));
  page.length += line.size();
}

status_page write_page(const ticket_office& office, const popcorn_stand& stand) {
  status_page page;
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
  const status_page page = write_page(office, stand);
  std::printf("%.*s", static_cast<int>(page.length), page.text.data());
}
