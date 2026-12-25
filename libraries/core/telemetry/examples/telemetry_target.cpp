// Target of decision 0256: what this library's guide should be able to show. Not built yet.
//
// One page with the numbers of the whole cinema, as a web server would send it.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vtr/telemetry/counters.hpp>
#include <vtr/telemetry/histogram.hpp>

namespace telemetry = vtr::telemetry;
using telemetry::counter, telemetry::gauge, telemetry::peak;

struct ticket_office {
  std::uint64_t free_seats = 80, sold = 0, refused = 0;

  void sell(std::uint64_t tickets) {
    if (tickets > free_seats) {
      ++refused;
      return;
    }
    sold += tickets;
    free_seats -= tickets;
  }
  void report(auto& emit) const {
    emit("tickets", counter("sold", sold), counter("refused", refused),
         gauge("free_seats", free_seats));
  }
};

struct popcorn_stand {
  std::uint64_t queue = 0, longest_queue = 0;
  telemetry::histogram<3> waited{30, 60, 300}; // seconds
  int freezer = -18;                           // degrees

  void arrive() { longest_queue = std::max(longest_queue, ++queue); }
  void serve(std::uint64_t seconds) {
    --queue;
    waited.add(seconds);
  }
  void report(auto& emit) const {
    emit("popcorn", gauge("queue", queue), peak("longest_queue", longest_queue),
         gauge("freezer_celsius", freezer));
    waited.report(emit, "popcorn.waited_seconds");
  }
};

int main() {
  ticket_office office;
  popcorn_stand stand;
  for (const auto family : {2u, 5u, 4u, 70u}) {
    office.sell(family);
    stand.arrive();
  }
  for (const auto seconds : {20u, 45u, 400u})
    stand.serve(seconds);

  std::string page;
  telemetry::report(
      telemetry::text(page), [&](auto& emit) { office.report(emit); },
      [&](auto& emit) { stand.report(emit); });
  std::fputs(page.c_str(), stdout);
}
