// A heap in an array, as a program without an operating system makes one: pictures come in,
// and most are thrown out again.
#include <cstddef>
#include <cstdio>
#include <map>
#include <random>
#include <vector>
#include <vtr/allocators/std_adapter.hpp>
#include <vtr/gheap/heap_over.hpp>
#include <vtr/gheap/pages_in.hpp>
#include <vtr/random/system.hpp>

// guide: heap
// The memory that the heap may use, and where its key comes from. On a board that is its
// random number generator; here it is Linux's.
alignas(2 << 20) std::byte memory[400 << 20];
using heap = vtr::gheap::heap_over<vtr::gheap::pages_in<memory>, vtr::random::system_source>;
// guide: end
using picture = std::vector<std::byte, vtr::alloc::std_allocator<std::byte, heap>>;

int main() {
  std::minstd_rand random; // the same sizes each time
  std::map<int, picture> cache;
  for (int number = 0; number < 2000; ++number)
    cache.emplace(number, picture(1'000 + random() % 300'000)); // 1 to 300 kB
  std::printf("2,000 pictures:    %3zu MiB\n", heap::footprint() >> 20);

  std::erase_if(cache, [](const auto& entry) { return entry.first % 10 != 0; });
  std::printf("nine of ten gone:  %3zu MiB\n", heap::footprint() >> 20);

  cache.clear();
  heap::give_back();
  std::printf("all gone:          %3zu MiB\n", heap::footprint() >> 20);
}
