// A test of the printer: a thousand mornings, each with other times, and no page between
// another document's pages in any of them.
#include "printer.hpp"

#include <cstdio>

// guide: test
task<void> morning(exec::executor& ex, sim::world& world, printer& p) {
  const auto a_while = [&] { return time::milliseconds(1 + int(world.random().below(20))); };
  exec::task_scope people(ex);
  for (const char* document : {"aaaa", "bbb", "cc"}) {
    co_await ex.sleep_for(a_while());
    people.spawn(print(ex, p, document, a_while()));
  }
  co_await people.join();
}

std::string paper_after(std::uint64_t seed) {
  sim::world world(seed);
  sim::virtual_clock clock(world);
  exec::executor ex{time::clock_ref(clock)};
  printer office{sync::mutex(ex), {}};
  exec::run(ex, morning(ex, world, office), world);
  return office.paper;
}

int main() {
  int whole = 0;
  for (std::uint64_t seed = 1; seed <= 1000; ++seed)
    whole += paper_after(seed) == "aaaabbbcc";
  std::printf("%d of 1000 mornings: each document in one piece, in the order they came\n", whole);
}
// guide: end
