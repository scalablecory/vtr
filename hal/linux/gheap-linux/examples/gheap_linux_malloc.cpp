// The same game server on the C library's malloc: what it does by itself, and what malloc_trim
// costs.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <malloc.h>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

using place = std::vector<std::string>;
using clock_type = std::chrono::steady_clock;

place build(int things) {
  place made;
  made.reserve(static_cast<std::size_t>(things));
  for (int i = 0; i < things; ++i)
    made.emplace_back(100 + i * 7 % 1901, '.');
  return made;
}

// What the process has in memory, as Linux counts it.
long resident_mib() {
  long size = 0, resident = 0;
  if (std::FILE* const file = std::fopen("/proc/self/statm", "r")) {
    if (std::fscanf(file, "%ld %ld", &size, &resident) != 2)
      resident = 0;
    std::fclose(file);
  }
  return resident * ::sysconf(_SC_PAGESIZE) >> 20;
}

double ms(clock_type::duration time) {
  return std::chrono::duration<double, std::milli>(time).count();
}

int main() {
  const place town = build(20'000);
  place dungeon = build(300'000);
  std::printf("%-26s %3ld MiB\n", "town and dungeon:", resident_mib());

  auto next = clock_type::now();
  clock_type::duration longest{};
  // guide: trim
  for (int tick = 0; tick < 160; ++tick, std::this_thread::sleep_until(next)) {
    next += std::chrono::milliseconds(16);
    const auto start = clock_type::now();
    dungeon.resize(dungeon.size() - std::min<std::size_t>(dungeon.size(), 3000));
    longest = std::max(longest, clock_type::now() - start);
  }
  std::printf("%-26s %3ld MiB\n", "the dungeon is closed:", resident_mib());
  std::printf("the longest tick took %.2f ms\n", ms(longest));

  const auto start = clock_type::now();
  ::malloc_trim(0);
  const auto took = clock_type::now() - start;
  std::printf("%-26s %3ld MiB, in one step of %.0f ms\n", "after malloc_trim:", resident_mib(),
              ms(took));
  // guide: end
}
