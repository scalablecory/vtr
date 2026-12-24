// A game server closes a dungeon while people play in the town, and gives its memory back to
// Linux a little in each tick, so that nobody notices.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>
#include <vtr/allocators/std_adapter.hpp>
#include <vtr/gheap/linux.hpp>

using heap = vtr::gheap::general_heap;
template <class T>
using on_heap = vtr::alloc::std_allocator<T, heap>;
using thing = std::basic_string<char, std::char_traits<char>, on_heap<char>>; // a chest, a door
using place = std::vector<thing, on_heap<thing>>;

place build(int things) {
  place made;
  for (int i = 0; i < things; ++i)
    made.emplace_back(100 + i * 7 % 1901, '.'); // 100 to 2,000 bytes
  return made;
}

void show(const char* when) {
  const auto memory = heap::stats().store;
  std::printf("%-26s %3zu MiB\n", when, (memory.held - memory.returned) >> 20);
}

int main() {
  using clock = std::chrono::steady_clock;
  const place town = build(20'000);
  place dungeon = build(300'000);
  show("town and dungeon:");

  auto next = clock::now();
  clock::duration longest{};
  for (bool closing = true; closing; std::this_thread::sleep_until(next)) {
    next += std::chrono::milliseconds(16); // 60 ticks a second
    const auto start = clock::now();
    // The players' moves would come here.
    dungeon.resize(dungeon.size() - std::min<std::size_t>(dungeon.size(), 3000));
    closing = heap::collect() != vtr::gheap::more::none || !dungeon.empty();
    longest = std::max(longest, clock::now() - start);
  }
  show("the dungeon is closed:");
  std::printf("the longest tick took %.2f ms\n",
              std::chrono::duration<double, std::milli>(longest).count());
}
