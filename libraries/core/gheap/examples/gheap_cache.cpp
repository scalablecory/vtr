// A photo viewer's cache: pictures of every size come in, most are thrown out again in no
// particular order, and their memory goes back to the system.
#include <cstddef>
#include <cstdio>
#include <map>
#include <random>
#include <vector>
#include <vtr/allocators/std_adapter.hpp>
#include <vtr/gheap/linux.hpp>

using heap = vtr::gheap::general_heap; // one for the whole program: there is no object to pass
using picture = std::vector<std::byte, vtr::alloc::std_allocator<std::byte, heap>>;

void show(const char* when, const std::map<int, picture>& cache) {
  std::size_t bytes = 0;
  for (const auto& [number, one] : cache)
    bytes += one.size();
  const auto store = heap::stats().store;
  std::printf("%-21s %4zu pictures, %3zu MiB, in %3zu MiB of memory\n", when, cache.size(),
              bytes >> 20, (store.held - store.returned) >> 20);
}

int main() {
  // guide: cache
  std::minstd_rand random; // the same sizes each time
  std::map<int, picture> cache;
  for (int number = 0; number < 2000; ++number)
    cache.emplace(number, picture(1'000 + random() % 300'000)); // 1 to 300 kB
  show("a long evening:", cache);

  std::erase_if(cache, [](const auto& entry) { return entry.first % 10 != 0; });
  show("nine of ten gone:", cache);

  heap::give_back(); // before a long time of little use
  show("given back:", cache);

  cache.clear();
  heap::give_back();
  show("the viewer closes:", cache);
  // guide: end
}
