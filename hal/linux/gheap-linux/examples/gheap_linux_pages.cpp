// Looks whether Linux backs a big table with large pages, which make random reads faster.
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>
#include <vtr/allocators/std_adapter.hpp>
#include <vtr/gheap/linux.hpp>

// guide: heap
using heap = vtr::gheap::hugetlb_heap; // general_heap, or this one where pages are set aside
// guide: end

// guide: ask
// How much of this process is in large pages that Linux made, and in ones set aside, in MiB.
void show_large_pages() {
  std::ifstream file("/proc/self/smaps_rollup");
  long made = 0, set_aside = 0;
  for (std::string word; file >> word;)
    if (word == "AnonHugePages:")
      file >> made;
    else if (word == "Private_Hugetlb:")
      file >> set_aside;
  std::printf("%ld MiB in large pages, %ld MiB in pages set aside\n", made >> 10, set_aside >> 10);
}
// guide: end

int main() {
  const std::vector<std::uint64_t, vtr::alloc::std_allocator<std::uint64_t, heap>> prices(
      16 << 20, 1); // 128 MiB
  std::printf("a table of %zu MiB\n", prices.size() * sizeof prices[0] >> 20);
  show_large_pages();
}
