// A heap for a container with little memory: above 64 MiB it keeps nothing for later. Beside
// it, the ready-made one.
#include <cstdio>
#include <vector>
#include <vtr/gheap/linux.hpp>

// guide: system
struct frugal_system : vtr::gheap::linux_heap_system<vtr::alloc::mmap_provider> {
  static vtr::gheap::store_options options() noexcept { return {.memory_target = 64 << 20}; }
};
using frugal_heap = vtr::gheap::system_heap<frugal_system>;
// guide: end

template <class Heap>
void show(const char* when) {
  const auto memory = Heap::stats().store;
  std::printf("  %-22s %3zu MiB\n", when, (memory.held - memory.returned) >> 20);
}

// 200,000 visitors come, and one in a hundred stays.
template <class Heap>
void evening(const char* name) {
  std::printf("%s\n", name);
  std::vector<void*> visitors;
  for (std::size_t i = 0; i < 200'000; ++i)
    if (void* const visitor = Heap::allocate(100 + i * 7919 % 1900))
      visitors.push_back(visitor);
  show<Heap>("all are here:");

  for (std::size_t i = 0; i < visitors.size(); ++i)
    if (i % 100 != 0)
      Heap::deallocate(visitors[i]);
  while (Heap::collect() == vtr::gheap::more::now) {
    // A server would look for work here, between two steps.
  }
  show<Heap>("one in a hundred left:");

  for (std::size_t i = 0; i < visitors.size(); i += 100)
    Heap::deallocate(visitors[i]);
}

int main() {
  evening<vtr::gheap::general_heap>("the ready-made heap");
  evening<frugal_heap>("the frugal one");
}
