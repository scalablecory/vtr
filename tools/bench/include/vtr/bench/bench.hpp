// Minimal microbenchmark harness (decision 0008). Prints the machine header required by
// design/performance-targets.md, then one line per benchmark: name, iterations, ns/op.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sched.h>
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

// True during a `--quick` smoke run (ctest's `<name>_smoke`). A benchmark whose problem
// size makes the smoke run slow picks a smaller size for it with `size()`, so the
// measured size is not shrunk to fit the smoke timeout (review 2026-12-09, C-G6).
inline bool& smoke_flag() {
  static bool quick = false;
  return quick;
}
inline bool smoke() { return smoke_flag(); }
template <class T>
inline T size(T smoke_size, T measured_size) {
  return smoke() ? smoke_size : measured_size;
}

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

inline void print_header(int cpu, int repeat) {
  std::printf("# compiler: %s\n", __VERSION__);
#ifdef __OPTIMIZE__
  std::printf("# optimized: yes\n");
#else
  std::printf("# optimized: no (results not meaningful)\n");
#endif
  std::printf("# cpu: %s\n# hardware threads: %u\n", cpu_model().c_str(),
              std::thread::hardware_concurrency());
  if (cpu >= 0)
    std::printf("# affinity: pinned to cpu %d\n", cpu);
  else
    std::printf("# affinity: not pinned\n");
  std::printf("# ns/op: median of %d runs\n", repeat);
  // The load when the run started, so every result carries how shared the machine was
  // (tools/perf/lock.py refuses to start a measurement above its threshold).
  if (std::FILE* f = std::fopen("/proc/loadavg", "r")) {
    double one = 0, five = 0;
    if (std::fscanf(f, "%lf %lf", &one, &five) == 2)
      std::printf("# load average: %.2f (1 min), %.2f (5 min)\n", one, five);
    std::fclose(f);
  }
  if (const char* held = std::getenv("VTR_PERF_LOCK"))
    std::printf("# machine lock: %s\n", held);
  else
    std::printf("# machine lock: not held (run through tools/perf/lock.py to measure)\n");
}

inline double time_ns(const entry& e, std::uint64_t n) {
  auto t0 = std::chrono::steady_clock::now();
  e.fn(n);
  auto t1 = std::chrono::steady_clock::now();
  return std::chrono::duration<double, std::nano>(t1 - t0).count();
}

// Options: --quick (a smoke run: 1000 iterations, once, and `smoke()` true), --repeat N (runs per
// benchmark, default 5; the median is printed), --cpu K (pin to CPU K), --filter TEXT (only
// benchmarks whose name contains TEXT), --iterations N (each benchmark run once for exactly N
// iterations, 0 included, no calibration: what tools/perf/insn.py counts instructions over).
inline int main(int argc, char** argv) {
  bool quick = false;
  int repeat = 5, cpu = -1;
  long long fixed = -1;
  const char* filter = nullptr;
  for (int i = 1; i < argc; ++i) {
    const bool more = i + 1 < argc;
    if (std::strcmp(argv[i], "--quick") == 0) {
      quick = true;
    } else if (std::strcmp(argv[i], "--iterations") == 0 && more) {
      fixed = std::atoll(argv[++i]);
      if (fixed < 0) {
        std::fprintf(stderr, "--iterations takes a count of 0 or more\n");
        return 2;
      }
    } else if (std::strcmp(argv[i], "--repeat") == 0 && more) {
      repeat = std::atoi(argv[++i]);
    } else if (std::strcmp(argv[i], "--cpu") == 0 && more) {
      cpu = std::atoi(argv[++i]);
    } else if (std::strcmp(argv[i], "--filter") == 0 && more) {
      filter = argv[++i];
    } else {
      std::fprintf(stderr,
                   "usage: %s [--quick] [--repeat N] [--cpu K] [--filter TEXT] [--iterations N]\n",
                   argv[0]);
      return 2;
    }
  }
  smoke_flag() = quick;
  if (quick || repeat < 1)
    repeat = 1;
  if (cpu >= 0) {
    ::cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    if (::sched_setaffinity(0, sizeof set, &set) != 0) {
      std::fprintf(stderr, "cannot pin to cpu %d\n", cpu);
      return 2;
    }
  }
  print_header(cpu, repeat);
  for (auto& e : registry()) {
    if (filter && e.name.find(filter) == std::string_view::npos)
      continue;
    if (fixed >= 0) { // one run of exactly `fixed` iterations
      const auto n = static_cast<std::uint64_t>(fixed);
      const double ns = time_ns(e, n);
      std::printf("%-48.*s %14llu iters %12.2f ns/op\n", static_cast<int>(e.name.size()),
                  e.name.data(), static_cast<unsigned long long>(n),
                  n == 0 ? 0.0 : ns / static_cast<double>(n));
      continue;
    }
    // Calibrate: grow the count until one run takes 0.1 s, then time `repeat` runs of it.
    std::uint64_t n = quick ? 1000 : 1;
    double ns = time_ns(e, n);
    while (!quick && ns < 1e8 && n < (1ull << 40)) {
      n *= 4;
      ns = time_ns(e, n);
    }
    std::vector<double> runs{ns};
    while (static_cast<int>(runs.size()) < repeat)
      runs.push_back(time_ns(e, n));
    std::sort(runs.begin(), runs.end());
    const double median = runs[runs.size() / 2];
    std::printf("%-48.*s %14llu iters %12.2f ns/op\n", static_cast<int>(e.name.size()),
                e.name.data(), static_cast<unsigned long long>(n), median / static_cast<double>(n));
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
