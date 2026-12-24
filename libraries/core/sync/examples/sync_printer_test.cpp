// A test of the printer: a thousand mornings, each with other times, and no page between
// another document's pages in any of them.
#include "printer.hpp"

#include <cstdio>

// What the lock is for: the same, without it.
task<void> print_at_once(exec::executor& ex, printer& p, std::string document,
                         time::duration page) {
  for (const char letter : document) {
    co_await ex.sleep_for(page);
    p.paper += letter;
  }
}

// guide: test
using way_to_print = decltype(print)&; // with the lock or without

task<void> morning(exec::executor& ex, sim::world& world, printer& p, way_to_print print) {
  const auto a_while = [&] { return time::milliseconds(1 + int(world.random().below(20))); };
  exec::task_scope people(ex);
  for (const char* document : {"aaaa", "bbb", "cc"}) {
    co_await ex.sleep_for(a_while());
    people.spawn(print(ex, p, document, a_while()));
  }
  co_await people.join();
}

// Of 1000 mornings, those with each document in one piece, in the order they came.
int right(way_to_print print) {
  int whole = 0;
  for (std::uint64_t seed = 1; seed <= 1000; ++seed) {
    sim::world world(seed);
    sim::virtual_clock clock(world);
    exec::executor ex{time::clock_ref(clock)};
    printer office{sync::mutex(ex), {}};
    exec::run(ex, morning(ex, world, office, print), world);
    whole += office.paper == "aaaabbbcc";
  }
  return whole;
}

int main() {
  std::printf("with the lock %d of 1000, without it %d\n", right(print), right(print_at_once));
}
// guide: end
