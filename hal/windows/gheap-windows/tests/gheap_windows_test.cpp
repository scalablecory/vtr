// The general heap in a Windows process: what the process has in memory and what Windows has
// charged it while blocks come and go, threads that free each other's blocks and end, the
// wait before memory goes back, and that misuse still ends the program.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <thread>
#include <vector>
#include <vtr/allocators/std_adapter.hpp>
#include <vtr/gheap/windows.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <Psapi.h>

using namespace vtr;
using namespace vtr::gheap;

namespace {

constexpr std::size_t mib = std::size_t{1} << 20;

struct process_memory {
  std::size_t resident = 0, committed = 0;
};
process_memory now() {
  PROCESS_MEMORY_COUNTERS counters{};
  REQUIRE(::K32GetProcessMemoryInfo(::GetCurrentProcess(), &counters, sizeof counters));
  return {.resident = counters.WorkingSetSize, .committed = counters.PagefileUsage};
}
void show(const char* when, std::size_t footprint, process_memory process) {
  std::printf("  %-20s footprint %3zu MiB, in memory %3zu MiB, charged %3zu MiB\n", when,
              footprint / mib, process.resident / mib, process.committed / mib);
}

// `memory()` is derived's own, so each is a heap of its own.
struct waiting_provider : alloc::virtual_provider {};
template <class Provider, store_options Options>
struct own_system : windows_heap_system {
  using provider = Provider;
  static provider& memory() noexcept {
    static constinit provider regions;
    return regions;
  }
  static store_options options() noexcept { return Options; }
};

} // namespace

TEST_CASE("gheap windows: freed memory leaves the process, and stays charged until its segment "
          "goes") {
  using heap = general_heap;
  const process_memory before = now();
  std::vector<std::byte*> blocks;
  for (std::size_t i = 0; i < 50'000; ++i) {
    blocks.push_back(static_cast<std::byte*>(heap::allocate(4'000)));
    REQUIRE(blocks.back() != nullptr);
    std::memset(blocks.back(), 0x5a, 4'000);
  }
  const process_memory full = now();
  const std::size_t full_footprint = heap::footprint();
  show("50,000 blocks:", full_footprint, full);
  CHECK(full.resident >= before.resident + 190 * mib);
  CHECK(full_footprint >= 190 * mib);

  // One block in 200 stays: with 2 MiB segments of some 500 blocks, one or more in each.
  for (std::size_t i = 0; i < blocks.size(); ++i)
    if (i % 200 != 0)
      heap::deallocate(blocks[i]);
  heap::give_back();
  const process_memory sparse = now();
  const std::size_t sparse_footprint = heap::footprint();
  show("one in 200 stays:", sparse_footprint, sparse);
  CHECK(sparse_footprint < full_footprint / 4);
  CHECK(sparse.resident + 140 * mib < full.resident);    // it has left the process
  CHECK(sparse.committed + 40 * mib > full.committed);   // Windows still counts it
  for (std::size_t i = 0; i < blocks.size(); i += 200) { // what stayed is as it was
    CHECK(blocks[i][0] == std::byte{0x5a} && blocks[i][3'999] == std::byte{0x5a});
    heap::deallocate(blocks[i]);
  }
  heap::give_back();
  const process_memory empty = now();
  show("none:", heap::footprint(), empty);
  CHECK(heap::footprint() < mib);
  CHECK(empty.committed + 180 * mib < full.committed); // the segments have gone, charge and all
}

TEST_CASE("gheap windows: pages given back are used again, by blocks and by containers") {
  using heap = general_heap;
  for (int round = 0; round < 5; ++round) {
    std::map<int, std::vector<int, alloc::std_allocator<int, heap>>> cache;
    for (int i = 0; i < 500; ++i)
      cache[i].assign(static_cast<std::size_t>(1'000 + i * 37), i);
    std::erase_if(cache, [](const auto& one) { return one.first % 7 != 0; });
    heap::give_back();
    for (int i = 0; i < 500; ++i)
      cache[i].resize(static_cast<std::size_t>(1'000 + i * 37), i);
    for (const auto& [number, values] : cache)
      CHECK(values.front() == number && values.back() == number);
  }
  heap::give_back();
  CHECK(heap::footprint() < mib);
}

TEST_CASE("gheap windows: threads come and go, and free each other's blocks") {
  using heap = general_heap;
  std::atomic<std::uintptr_t*> shelf[64]{};
  std::atomic<int> wrong{0};
  for (int round = 0; round < 4; ++round) {
    std::vector<std::jthread> threads;
    for (std::uintptr_t t = 0; t < 8; ++t)
      threads.emplace_back([&, t] {
        for (std::uintptr_t i = 0; i < 20'000; ++i) {
          const std::size_t words = 1 + (i * 31 + t) % 600;
          auto* const block =
              static_cast<std::uintptr_t*>(heap::allocate(words * sizeof(std::uintptr_t)));
          if (block == nullptr) {
            ++wrong;
            continue;
          }
          const auto mark = reinterpret_cast<std::uintptr_t>(block);
          block[0] = mark;
          block[words - 1] = mark;
          std::uintptr_t* const old = shelf[(i * 7 + t) % 64].exchange(block);
          if (old != nullptr) {
            wrong += old[0] != reinterpret_cast<std::uintptr_t>(old);
            heap::deallocate(old);
          }
        }
      });
  }
  for (auto& place : shelf)
    heap::deallocate(place.load());
  CHECK_EQ(wrong.load(), 0);
  CHECK(heap::stats().heaps <= 10u); // those of the threads that ended are taken over
  heap::give_back();
  CHECK(heap::footprint() < 2 * mib);
}

TEST_CASE("gheap windows: memory waits for its next use before it goes back") {
  using heap = system_heap<own_system<waiting_provider, store_options{.purge_delay_ms = 200}>>;
  heap::deallocate(heap::allocate(20 * mib));
  CHECK(heap::footprint() >= 20 * mib);
  CHECK(heap::collect() == more::later);
  CHECK(heap::footprint() >= 20 * mib);
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  for (int i = 0; i < 10; ++i)
    (void)heap::collect();
  CHECK(heap::footprint() < mib);
}

TEST_CASE("gheap windows: a program that Windows gives no memory ends and says what it wanted") {
  CHECK(testing::panics_saying( // more than a process has addresses
      "out of memory: general heap, 281474976710656 bytes",
      [] { (void)general_heap::allocate(std::size_t{1} << 48); }));
}

TEST_CASE("gheap windows: a second free ends the program") {
  CHECK(testing::panics([] {
    void* const block = general_heap::allocate(100);
    general_heap::deallocate(block);
    general_heap::deallocate(block);
  }));
}
