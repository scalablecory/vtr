// One thread takes blocks of 104 bytes and hands them to another, which frees them. What does
// a block cost, with core-cache, with vtr's default pool and with malloc? The library
// core-cache was removed after this (decision 0040, second amendment), so run it on main's
// commit 4cfa97f17, the last to have it:
//
//   tools/check.py build -p linux-gcc vtr_allocators_hosted
//   tools/probe.py research/core-cache/handover.cpp -p linux-gcc --link allocators-hosted
//       --flags="-include $PWD/hal/linux/allocators-hosted/src/system_chunks.cpp"
//
// The threads run on two cores that share no first or second level cache. Each line is the
// best of nine runs. Results: results-2026-12-24.txt.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <pthread.h>
#include <thread>
#include <vtr/allocators/pool.hpp>
#include <vtr/core-cache/core_cache.hpp>
#include <vtr/sync/rings.hpp>

struct packet {
  unsigned number;
  char bytes[100];
};
constexpr unsigned packets = 10'000'000;
using heaps_of_two = vtr::core_cache::core_heaps<2>;
alignas(64) std::byte region[256 * 1024];
heaps_of_two heaps(region);
vtr::sync::spsc_ring<packet*, 64> box;

struct cached {
  static void* take() {
    void* place = heaps.on(0).allocate(sizeof(packet));
    if (place == nullptr)
      (void)heaps.on(0).collect();
    return place;
  }
  static void give(packet* p) { heaps.on(1).deallocate(p); }
  static void idle() { (void)heaps.on(1).flush(); }
};
struct pooled {
  static void* take() { return vtr::alloc::default_pool::allocate(sizeof(packet)); }
  static void give(packet* p) { vtr::alloc::default_pool::deallocate(p, sizeof(packet)); }
  static void idle() {}
};
struct standard {
  static void* take() { return std::malloc(sizeof(packet)); }
  static void give(packet* p) { std::free(p); }
  static void idle() {}
};

void run_on(int cpu) {
  cpu_set_t only;
  CPU_ZERO(&only);
  CPU_SET(cpu, &only);
  pthread_setaffinity_np(pthread_self(), sizeof only, &only);
}

template <class Memory>
double handover() {
  const auto start = std::chrono::steady_clock::now();
  std::thread taker([] {
    run_on(2);
    for (unsigned number = 0; number < packets;) {
      void* place = Memory::take();
      if (place == nullptr)
        continue;
      packet* next = new (place) packet;
      next->number = number++;
      while (!box.try_push(next)) {
      }
    }
  });
  run_on(4);
  unsigned long long sum = 0;
  for (unsigned done = 0; done < packets;) {
    const std::size_t taken = box.drain([&](packet*&& next) noexcept {
      sum += next->number;
      Memory::give(next);
    });
    done += static_cast<unsigned>(taken);
    if (taken == 0)
      Memory::idle();
  }
  taker.join();
  const std::chrono::duration<double, std::nano> all = std::chrono::steady_clock::now() - start;
  if (sum != 1ull * packets * (packets - 1) / 2)
    std::puts("WRONG SUM");
  return all.count() / packets;
}

int main() {
  double best[3] = {1e9, 1e9, 1e9}, worst[3] = {};
  for (int round = 0; round < 9; ++round) {
    const double took[3] = {handover<cached>(), handover<pooled>(), handover<standard>()};
    for (int i = 0; i < 3; ++i) {
      best[i] = std::min(best[i], took[i]);
      worst[i] = std::max(worst[i], took[i]);
    }
  }
  const char* names[] = {"core-cache", "default_pool", "malloc"};
  for (int i = 0; i < 3; ++i)
    std::printf("%-12s %5.1f to %5.1f ns a block\n", names[i], best[i], worst[i]);
}
