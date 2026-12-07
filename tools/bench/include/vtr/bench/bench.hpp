// Minimal microbenchmark harness (decision 0008). Prints the machine header required by
// design/performance-targets.md, then one line per benchmark: name, iterations, ns/op.
#pragma once

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace vtr::bench {

template <class T>
inline void do_not_optimize(T const& v) {
  asm volatile("" : : "r,m"(v) : "memory");
}
inline void clobber() { asm volatile("" : : : "memory"); }

struct entry {
  std::string_view name;
  void (*fn)(std::uint64_t iterations);
};

inline std::vector<entry>& registry() {
  static std::vector<entry> r;
  return r;
}

struct registrar {
  registrar(std::string_view n, void (*f)(std::uint64_t)) { registry().push_back({n, f}); }
};

inline std::string cpu_model() {
  std::ifstream in("/proc/cpuinfo");
  std::string line;
  while (std::getline(in, line))
    if (line.rfind("model name", 0) == 0)
      return line.substr(line.find(':') + 2);
  return "unknown";
}

inline void print_header() {
  std::printf("# compiler: %s\n", __VERSION__);
#ifdef __OPTIMIZE__
  std::printf("# optimized: yes\n");
#else
  std::printf("# optimized: no (results not meaningful)\n");
#endif
  std::printf("# cpu: %s\n# hardware threads: %u\n", cpu_model().c_str(),
              std::thread::hardware_concurrency());
  std::printf("# affinity: not pinned\n");
}

inline int main(int argc, char** argv) {
  bool quick = argc > 1 && std::strcmp(argv[1], "--quick") == 0;
  print_header();
  for (auto& e : registry()) {
    std::uint64_t n = quick ? 1000 : 1;
    double ns = 0;
    for (;;) {
      auto t0 = std::chrono::steady_clock::now();
      e.fn(n);
      auto t1 = std::chrono::steady_clock::now();
      ns = std::chrono::duration<double, std::nano>(t1 - t0).count();
      if (quick || ns > 2e8 || n > (1ull << 40))
        break;
      n *= 4;
    }
    std::printf("%-48.*s %14llu iters %12.2f ns/op\n", static_cast<int>(e.name.size()),
                e.name.data(), static_cast<unsigned long long>(n), ns / static_cast<double>(n));
  }
  return 0;
}

} // namespace vtr::bench

#define VTR_BENCH_CAT2(a, b) a##b
#define VTR_BENCH_CAT(a, b) VTR_BENCH_CAT2(a, b)
#define BENCHMARK(name, iters)                                                                     \
  static void VTR_BENCH_CAT(vtr_bench_, __LINE__)(std::uint64_t iters);                            \
  static ::vtr::bench::registrar VTR_BENCH_CAT(vtr_bench_reg_, __LINE__){                          \
      name, &VTR_BENCH_CAT(vtr_bench_, __LINE__)};                                                 \
  static void VTR_BENCH_CAT(vtr_bench_, __LINE__)(std::uint64_t iters)
#define VTR_BENCH_MAIN                                                                             \
  int main(int argc, char** argv) { return ::vtr::bench::main(argc, argv); }
