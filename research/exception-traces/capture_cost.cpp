// What throw-trace's capture adds to a throw and its catch, by the depth of the stack. Not
// built by the tree. Compile it twice with -O2 -DNDEBUG: once alone, and once with the
// options that build.ninja has for throw_trace_example (LINK_FLAGS, LINK_LIBRARIES and
// system_chunks.cpp.o), and compare what the two print and what `size` says of them.
#include <chrono>
#include <cstdio>
#include <exception>
#include <string>

[[gnu::noinline]] int cents(const std::string& text) {
  return static_cast<int>(std::stod(text) * 100);
}

// Calls `cents` from `depth` functions further down.
[[gnu::noinline]] int down(int depth, const std::string& text) {
  int result = depth == 0 ? cents(text) : down(depth - 1, text);
  asm volatile("" : "+r"(result)); // or the calls become a loop
  return result;
}

int main() {
  const std::string bad = "free", good = "3.20";
  for (const int depth : {0, 5, 20}) {
    double thrown = 1e30, plain = 1e30;
    long caught = 0, sum = 0;
    const int n = 20000;
    for (int round = 0; round < 15; ++round) {
      auto start = std::chrono::steady_clock::now();
      for (int i = 0; i < n; ++i)
        try {
          sum += down(depth, bad);
        } catch (const std::exception&) {
          ++caught;
        }
      std::chrono::duration<double, std::nano> took = std::chrono::steady_clock::now() - start;
      thrown = took.count() / n < thrown ? took.count() / n : thrown;
      start = std::chrono::steady_clock::now();
      for (int i = 0; i < n; ++i)
        sum += down(depth, good);
      took = std::chrono::steady_clock::now() - start;
      plain = took.count() / n < plain ? took.count() / n : plain;
    }
    std::printf("%2d calls deep: thrown and caught %6.0f ns, no throw %4.0f ns (%ld, %ld)\n",
                depth, thrown, plain, caught, sum & 1);
  }
}
