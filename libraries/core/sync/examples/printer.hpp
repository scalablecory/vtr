// A printer that several tasks share, for two of the examples.
#pragma once

#include <string>
#include <vtr/exec/launch.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/sync/sync.hpp>

using namespace vtr;

// guide: printer
struct printer {
  sync::mutex one_at_a_time;
  std::string paper; // what came out
};

task<void> print(exec::executor& ex, printer& p, std::string document, time::duration page) {
  const auto mine = co_await p.one_at_a_time.lock();
  for (const char letter : document) {
    co_await ex.sleep_for(page); // other tasks run here
    p.paper += letter;
  }
} // `mine` ends, and the next document has the printer
// guide: end
