// Two parts of a cinema, each with its own numbers and a function that reports them.
#pragma once

#include <algorithm>
#include <cstdint>
#include <vtr/telemetry/counters.hpp>
#include <vtr/telemetry/histogram.hpp>

// guide: parts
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
  int freezer = -18;                           // degrees Celsius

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
// guide: end
