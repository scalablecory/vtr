// The jobs of a print server come and go all day, and any one can be cancelled. Their list
// takes its memory from the pool, which counts what it does.
#include <cstdio>
#include <list>
#include <vtr/allocators/std_adapter.hpp>

struct job {
  int number;
  char title[40];
};
using job_list = std::list<job, vtr::alloc::std_allocator<job>>;

void report(const char* when) {
  const auto pool = vtr::alloc::default_pool::stats();
  std::printf("%-9s %4llu jobs taken in, %3llu blocks of new memory\n", when,
              static_cast<unsigned long long>(pool.allocations),
              static_cast<unsigned long long>(pool.carved));
}

int main() {
  job_list waiting;
  int number = 0;
  while (number < 50)
    waiting.push_back({++number, "a letter"});
  report("morning");

  for (int hour = 0; hour < 8; ++hour)
    for (int i = 0; i < 100; ++i) {
      waiting.pop_front(); // printed
      waiting.push_back({++number, "a report"});
    }
  report("evening");
}
