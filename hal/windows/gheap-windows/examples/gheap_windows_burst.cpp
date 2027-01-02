// A server's bad evening: 100,000 visitors come, and all but one in a hundred leave again.
#include <cstdio>
#include <vector>
#include <vtr/gheap/windows.hpp>

using heap = vtr::gheap::general_heap; // one for the whole program: there is no object to pass

int main() {
  std::vector<void*> visitors;
  for (int i = 0; i < 100'000; ++i)
    visitors.push_back(heap::allocate(2'000));
  std::printf("%zu visitors: %zu MiB\n", visitors.size(), heap::footprint() >> 20);

  std::vector<void*> regulars;
  for (std::size_t i = 0; i < visitors.size(); ++i)
    if (i % 100 == 0)
      regulars.push_back(visitors[i]);
    else
      heap::deallocate(visitors[i]);
  heap::give_back(); // before a quiet night
  std::printf("%zu visitors: %zu MiB\n", regulars.size(), heap::footprint() >> 20);

  for (void* const visitor : regulars)
    heap::deallocate(visitor);
  heap::give_back();
  std::printf("0 visitors: %zu MiB\n", heap::footprint() >> 20);
}
