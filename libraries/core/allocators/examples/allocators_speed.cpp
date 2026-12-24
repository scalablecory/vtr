// What the pool is faster at than the C library's malloc, and what it is slower at.
#include <chrono>
#include <cstdio>
#include <list>
#include <map>
#include <random>
#include <vector>
#include <vtr/allocators/std_adapter.hpp>

// The quickest of five runs, in milliseconds.
template <class Work>
double milliseconds(Work work) {
  using clock = std::chrono::steady_clock;
  double best = 1e9;
  for (int run = 0; run < 5; ++run) {
    const auto start = clock::now();
    work();
    const std::chrono::duration<double, std::milli> took = clock::now() - start;
    best = took.count() < best ? took.count() : best;
  }
  return best;
}

template <template <class> class Allocator>
void measure(const char* name, const std::vector<int>& keys) {
  const double queue = milliseconds([] {
    std::list<long, Allocator<long>> waiting(100);
    for (int i = 0; i < 1'000'000; ++i) {
      waiting.pop_front();
      waiting.push_back(i);
    }
  });
  const double index = milliseconds([&] {
    std::map<int, int, std::less<>, Allocator<std::pair<const int, int>>> all;
    for (const int key : keys)
      all.emplace(key, 0);
  });
  std::printf("%-7s %5.1f ms the queue, %5.1f ms the map\n", name, queue, index);
}

template <class T>
using from_pool = vtr::alloc::std_allocator<T>;

int main() {
  std::mt19937 random(1);
  std::vector<int> keys(100'000);
  for (int& key : keys)
    key = static_cast<int>(random());
  measure<from_pool>("pool", keys);
  measure<std::allocator>("malloc", keys);
}
