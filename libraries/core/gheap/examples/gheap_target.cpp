// Target of decision 0256: what this library's guide should be able to show. Not built yet.
//
// A photo viewer's cache on a heap over the program's own pages: pictures of every size
// come in, and most are thrown out again in no particular order.
#include <cstddef>
#include <cstdio>
#include <map>
#include <random>
#include <vector>
#include <vtr/allocators/std_adapter.hpp>
#include <vtr/allocators_hosted/mmap_provider.hpp>
#include <vtr/gheap/heap_over.hpp>
#include <vtr/random/system.hpp>

// Where the memory comes from, and what the checks against misuse are keyed with. Here both
// are Linux's; a board names its pages and its random number generator.
using heap = vtr::gheap::heap_over<vtr::alloc::mmap_provider, vtr::random::system_source>;
using picture = std::vector<std::byte, vtr::alloc::std_allocator<std::byte, heap>>;

void show(const char* when, const std::map<int, picture>& cache) {
  std::size_t bytes = 0;
  for (const auto& [number, one] : cache)
    bytes += one.size();
  std::printf("%-18s %4zu pictures, %3zu MiB, in %3zu MiB of memory\n", when, cache.size(),
              bytes >> 20, heap::footprint() >> 20);
}

int main() {
  std::minstd_rand random; // the same sizes each time
  std::map<int, picture> cache;
  for (int number = 0; number < 2000; ++number)
    cache.emplace(number, picture(1'000 + random() % 300'000)); // 1 to 300 kB
  show("a long evening:", cache);

  std::erase_if(cache, [](const auto& entry) { return entry.first % 10 != 0; });
  show("nine of ten gone:", cache);
}
