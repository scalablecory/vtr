// Two parts of a cinema, each with its own numbers and a function that reports them.
#pragma once

#include <algorithm>
#include <cstdint>
#include <vtr/telemetry/counters.hpp>

// guide: parts
struct ticket_office {
  std::uint64_t free_seats = 80;
  std::uint64_t sold = 0;
  std::uint64_t refused = 0;

  void sell(std::uint64_t tickets) {
    if (tickets > free_seats) {
      ++refused;
      return;
    }
    sold += tickets;
    free_seats -= tickets;
  }
  void report(auto& emit) const {
    const vtr::telemetry::metric numbers[] = {
        {"sold", sold}, {"refused", refused}, vtr::telemetry::gauge("free_seats", free_seats)};
    emit("tickets", numbers);
  }
};

struct popcorn_stand {
  std::uint64_t queue = 0;
  std::uint64_t longest_queue = 0;

  void arrive() { longest_queue = std::max(longest_queue, ++queue); }
  void serve() { queue -= queue > 0 ? 1 : 0; }
  void report(auto& emit) const {
    const vtr::telemetry::metric numbers[] = {vtr::telemetry::gauge("queue", queue),
                                              vtr::telemetry::peak("longest_queue", longest_queue)};
    emit("popcorn", numbers);
  }
};
// guide: end
