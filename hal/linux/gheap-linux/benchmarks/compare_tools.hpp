// What gheap_compare's workloads measure with: a cheap clock, threads each on a core of its
// own, the kernel's account of the process's memory, and the processor's count of TLB misses.
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <linux/perf_event.h>
#include <sched.h>
#include <span>
#include <string>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <thread>
#include <unistd.h>
#include <vector>
#if defined(__x86_64__)
#include <x86intrin.h>
#endif

namespace compare {

// SplitMix64: the same sequence for every allocator.
class random_source {
public:
  explicit random_source(std::uint64_t seed) noexcept : state_(seed) {}
  std::uint64_t next() noexcept {
    std::uint64_t mixed = state_ += 0x9e3779b97f4a7c15u;
    mixed = (mixed ^ (mixed >> 30)) * 0xbf58476d1ce4e5b9u;
    mixed = (mixed ^ (mixed >> 27)) * 0x94d049bb133111ebu;
    return mixed ^ (mixed >> 31);
  }
  double unit() noexcept { return static_cast<double>(next() >> 11) * 0x1p-53; }

private:
  std::uint64_t state_;
};

// Pareto, shape 1: half of the sizes under 32 bytes, one in 64 over 1 KiB, none over 32 KiB.
inline std::size_t pareto_size(random_source& random) noexcept {
  const double size = 16.0 / (1.0 - random.unit());
  return size < 32768.0 ? static_cast<std::size_t>(size) : 32768;
}

inline double seconds() noexcept {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// A clock of a few nanoseconds' cost, for single calls: the time stamp counter where there is
// one that runs evenly (every x86-64 of the last decade).
inline std::uint64_t ticks() noexcept {
#if defined(__x86_64__)
  unsigned core;
  return __rdtscp(&core);
#else
  return static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
#endif
}
inline double ns_per_tick() {
  static const double value = [] {
    const double from = seconds();
    const std::uint64_t first = ticks();
    while (seconds() - from < 0.05) {
    }
    return (seconds() - from) * 1e9 / static_cast<double>(ticks() - first);
  }();
  return value;
}

inline void pause() noexcept {
#if defined(__x86_64__)
  _mm_pause();
#endif
}
// Waits for another thread: a spin, then the CPU given up, for a machine with fewer of them.
template <class F>
void wait_until(F ready) noexcept {
  for (int spins = 0; !ready(); ++spins)
    if (spins < 2000)
      pause();
    else
      ::sched_yield();
}

// One CPU of each core.
inline const std::vector<int>& cores() {
  static const std::vector<int> found = [] {
    std::vector<int> first;
    for (int cpu = 0; cpu < static_cast<int>(std::thread::hardware_concurrency()); ++cpu) {
      std::ifstream siblings("/sys/devices/system/cpu/cpu" + std::to_string(cpu) +
                             "/topology/thread_siblings_list");
      int lowest = cpu;
      siblings >> lowest;
      if (lowest == cpu)
        first.push_back(cpu);
    }
    if (first.empty())
      first.push_back(0);
    return first;
  }();
  return found;
}
inline void pin(std::size_t thread) {
  cpu_set_t set;
  CPU_ZERO(&set);
  CPU_SET(cores()[thread % cores().size()], &set);
  (void)::sched_setaffinity(0, sizeof set, &set); // a container may refuse: then unpinned
}

// Runs `work(thread)` on `threads` threads, each on a core of its own, all let go together.
// The seconds from there to the last one's end.
template <class F>
double on_threads(std::size_t threads, F work) {
  std::atomic<std::size_t> ready{0};
  std::atomic<bool> go{false};
  std::vector<std::thread> running;
  for (std::size_t i = 0; i < threads; ++i)
    running.emplace_back([&, i] {
      pin(i);
      ready.fetch_add(1);
      wait_until([&] { return go.load(std::memory_order_acquire); });
      work(i);
    });
  wait_until([&] { return ready.load() == threads; });
  const double from = seconds();
  go.store(true, std::memory_order_release);
  for (std::thread& one : running)
    one.join();
  return seconds() - from;
}

// An array of the harness's own, zeroed and touched, from no allocator that is measured.
template <class T>
class table {
public:
  explicit table(std::size_t count)
      : bytes_(count * sizeof(T)),
        items_(static_cast<T*>(::mmap(nullptr, bytes_, PROT_READ | PROT_WRITE,
                                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_POPULATE, -1, 0))),
        count_(count) {
    if (static_cast<void*>(items_) == MAP_FAILED)
      std::abort();
  }
  table(const table&) = delete;
  table& operator=(const table&) = delete;
  ~table() { ::munmap(items_, bytes_); }
  T& operator[](std::size_t at) noexcept { return items_[at]; }
  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  T* begin() noexcept { return items_; }
  T* end() noexcept { return items_ + count_; }

private:
  std::size_t bytes_;
  T* items_;
  std::size_t count_;
};

// What /proc says this process has in memory, in MiB.
struct memory_use {
  double resident = 0;
  double huge = 0; // of it, in huge pages of the kernel's making
};
inline memory_use memory_now() {
  memory_use now;
  std::ifstream rollup("/proc/self/smaps_rollup");
  for (std::string line; std::getline(rollup, line);) {
    long long kib = 0;
    if (std::sscanf(line.c_str(), "Rss: %lld", &kib) == 1)
      now.resident = static_cast<double>(kib) / 1024;
    else if (std::sscanf(line.c_str(), "AnonHugePages: %lld", &kib) == 1)
      now.huge = static_cast<double>(kib) / 1024;
  }
  return now;
}

// The loads this thread made in user mode whose address no data TLB had, as the kernel's generic
// event counts them. In a virtual machine an entry covers no more than the smaller of the
// guest's page and the host's behind it. A machine may have no such counter.
class tlb_counter {
public:
  tlb_counter() noexcept {
    perf_event_attr what{};
    what.size = sizeof what;
    what.type = PERF_TYPE_HW_CACHE;
    what.config = PERF_COUNT_HW_CACHE_DTLB | (PERF_COUNT_HW_CACHE_OP_READ << 8) |
                  (PERF_COUNT_HW_CACHE_RESULT_MISS << 16);
    what.exclude_kernel = 1;
    what.exclude_hv = 1;
    file_ = static_cast<int>(::syscall(SYS_perf_event_open, &what, 0, -1, -1, 0));
  }
  tlb_counter(const tlb_counter&) = delete;
  tlb_counter& operator=(const tlb_counter&) = delete;
  ~tlb_counter() {
    if (file_ >= 0)
      ::close(file_);
  }
  [[nodiscard]] bool counts() const noexcept { return file_ >= 0; }
  [[nodiscard]] std::uint64_t now() const noexcept {
    std::uint64_t value = 0;
    return file_ >= 0 && ::read(file_, &value, sizeof value) == sizeof value ? value : 0;
  }

private:
  int file_ = -1;
};

// Sorts `values` and returns the one below which `part` of them are.
inline double percentile(std::span<std::uint32_t> values, double part) {
  const auto at = static_cast<std::size_t>(part * static_cast<double>(values.size() - 1));
  std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(at), values.end());
  return static_cast<double>(values[at]);
}

} // namespace compare
