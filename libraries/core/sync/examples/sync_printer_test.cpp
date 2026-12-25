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

task<void> people_come(exec::executor& ex, sim::world& world, printer& office, way_to_print print,
                       exec::open_scope& people) {
  const auto a_while = [&] { return time::milliseconds(1 + int(world.random().below(20))); };
  for (const char* document : {"aaaa", "bbb", "cc"}) {
    co_await ex.sleep_for(a_while());
    people.start(print(ex, office, document, a_while()));
  }
}

// Whether each document came out in one piece, in the order they came.
task<bool> morning(exec::executor& ex, sim::world& world, way_to_print print) {
  printer office{sync::mutex(ex), {}};
  co_await exec::with_scope(
      [&](auto& people) { return people_come(ex, world, office, print, people); });
  co_return office.paper == "aaaabbbcc";
}

int right(way_to_print print) {
  int mornings = 0;
  for (std::uint64_t seed = 1; seed <= 1000; ++seed) {
    sim::world world(seed);
    mornings += exec::run(world, [&](auto& ex) { return morning(ex, world, print); });
  }
  return mornings;
}

int main() {
  std::printf("with the lock %d of 1000, without it %d\n", right(print), right(print_at_once));
}
// guide: end
