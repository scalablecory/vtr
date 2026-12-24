// Is every block back? Three packets of one core, of which the other core frees two. One
// thread plays both cores, so that the order of events is the same in each run.
#include <cstdio>
#include <vtr/core-cache/core_cache.hpp>

using memory = vtr::core_cache::core_heaps<2>;

// guide: home
// Brings every freed block back to its core. No other thread may use the heaps any more.
void bring_home(memory& heaps) {
  for (bool moving = true; moving;) {
    moving = false;
    for (std::size_t core = 0; core < 2; ++core)
      moving |= !heaps.on(core).flush(); // no room at the owner's: again, after it collects
    for (std::size_t core = 0; core < 2; ++core)
      moving |= heaps.on(core).collect() != 0;
  }
}
// guide: end

// guide: count
void report(const char* when, memory& heaps) {
  for (std::size_t core = 0; core < 2; ++core)
    std::printf("%s: core %zu has lent %llu bytes\n", when, core,
                static_cast<unsigned long long>(heaps.on(core).stats().live_bytes));
}

int main() {
  alignas(64) static std::byte region[64 * 1024];
  static memory heaps(region);
  void* first = heaps.on(0).allocate(104);
  void* second = heaps.on(0).allocate(104);
  void* forgotten = heaps.on(0).allocate(104);
  heaps.on(1).deallocate(first);
  heaps.on(1).deallocate(second);
  report("freed", heaps);
  bring_home(heaps);
  report("home", heaps);
  heaps.on(0).deallocate(forgotten);
  report("found it", heaps);
}
// guide: end
