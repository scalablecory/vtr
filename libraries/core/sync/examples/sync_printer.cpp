// Three people print at the same time, and nobody's pages lie between another's.
#include "printer.hpp"

#include <cstdio>

// guide: use
task<void> morning(exec::executor& ex) {
  printer office{sync::mutex(ex), {}};
  co_await exec::with_scope([&](exec::open_scope& people) {
    people.start(print(ex, office, "report ", 30_ms));
    people.start(print(ex, office, "tickets ", 5_ms));
    people.start(print(ex, office, "map", 10_ms));
  });
  std::printf("%s\n", office.paper.c_str());
}
// guide: end

int main() {
  sim::world world;
  exec::run(world, morning);
}
