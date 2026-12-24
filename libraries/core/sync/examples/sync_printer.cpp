// Three people print at the same time, and nobody's pages lie between another's.
#include "printer.hpp"

#include <cstdio>

// guide: use
task<void> morning(exec::executor& ex, printer& p) {
  exec::task_scope people(ex);
  people.spawn(print(ex, p, "report ", time::milliseconds(30)));
  people.spawn(print(ex, p, "tickets ", time::milliseconds(5)));
  people.spawn(print(ex, p, "map ", time::milliseconds(10)));
  co_await people.join();
}
// guide: end

int main() {
  sim::world world;
  sim::virtual_clock clock(world);
  exec::executor ex{time::clock_ref(clock)};
  printer office{sync::mutex(ex), {}};
  exec::run(ex, morning(ex, office), world);
  office.paper.pop_back(); // the space after the last page
  std::printf("%s\n", office.paper.c_str());
}
