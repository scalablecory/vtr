// The general heap on this kernel: which pages back it, read from /proc/self/smaps, while blocks
// come and go and once they are gone; that a forked child can use it; and that the reserved-pool
// one works on a machine with an empty pool. What a filled pool does is not shown here.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <span>
#include <string>
#include <sys/mman.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include <vtr/gheap/linux.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::gheap;

namespace {

constexpr std::size_t mib = std::size_t{1} << 20;

// Gives memory back at the first collect().
struct eager_system : linux_heap_system<alloc::mmap_provider> {
  static store_options options() noexcept { return {.purge_delay_ms = 0}; }
};
using eager_heap = system_heap<eager_system>;

// Above a target of nothing: free pages inside segments in use go back too. The heap's own bound
// on those is out of the way.
struct frugal_provider : alloc::mmap_provider {};
struct frugal_system : linux_heap_system<frugal_provider> {
  static store_options options() noexcept {
    return {.purge_delay_ms = 0, .memory_target = 0, .heap_free_bytes = std::size_t{1} << 30};
  }
};
using frugal_heap = system_heap<frugal_system>;

// What the kernel says of the mappings that hold `blocks`: the bytes in memory, those of them
// in transparent huge pages, and whether every one of the mappings was advised to take huge
// pages (MADV_HUGEPAGE, `hg` in VmFlags). How many huge pages the kernel gives depends on
// what it has free, so a test asserts the advice, and compares `huge` only with itself.
struct backing {
  std::size_t resident = 0, huge = 0, mappings = 0, advised = 0;
  bool all_advised() const { return mappings > 0 && advised == mappings; }
};
backing backing_of(const std::vector<std::byte*>& blocks) {
  std::ifstream smaps("/proc/self/smaps");
  backing total;
  bool counted = false;
  std::string line;
  while (std::getline(smaps, line)) {
    std::uintptr_t first = 0, last = 0;
    std::size_t kib = 0;
    if (std::sscanf(line.c_str(), "%lx-%lx ", &first, &last) == 2) {
      counted = false;
      for (const std::byte* block : blocks) {
        const auto at = reinterpret_cast<std::uintptr_t>(block);
        counted = counted || (at >= first && at < last);
      }
      total.mappings += counted ? 1 : 0;
    } else if (counted && std::sscanf(line.c_str(), "Rss: %zu kB", &kib) == 1) {
      total.resident += kib << 10;
    } else if (counted && std::sscanf(line.c_str(), "AnonHugePages: %zu kB", &kib) == 1) {
      total.huge += kib << 10;
    } else if (counted && line.starts_with("VmFlags:")) {
      total.advised += (line + " ").find(" hg ") != std::string::npos ? 1 : 0;
    }
  }
  return total;
}

template <class Heap>
std::vector<std::byte*> fill(std::size_t count, std::size_t bytes) {
  std::vector<std::byte*> blocks;
  for (std::size_t i = 0; i < count; ++i) {
    blocks.push_back(static_cast<std::byte*>(Heap::allocate(bytes)));
    REQUIRE(blocks.back() != nullptr);
    std::memset(blocks.back(), 0x5a, bytes);
  }
  return blocks;
}

// Whether the system backs an aligned, advised mapping with a huge page at all.
bool has_huge_pages() { return alloc::mmap_provider{}.page_sizes().contains(alloc::huge_page_2m); }

// Why /proc/self/smaps says nothing here, or null: asked of a mapping of the test's own, so that
// no fault of the heap can hide behind it. qemu's user mode answers with a file of its own, where
// nothing is resident and no advice is shown.
const char* smaps_is_silent() {
  void* const at =
      ::mmap(nullptr, 4 * mib, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  REQUIRE(at != MAP_FAILED);
  auto* const page = static_cast<std::byte*>(at);
  const bool took_advice = ::madvise(at, 4 * mib, MADV_HUGEPAGE) == 0;
  std::memset(page, 0x5a, 4 * mib);
  const backing own = backing_of({page});
  ::munmap(at, 4 * mib);
  if (own.resident == 0)
    return "/proc/self/smaps counts no byte of a mapping that was just written";
  if (took_advice && !own.all_advised())
    return "/proc/self/smaps does not show the advice that the kernel took";
  return nullptr;
}

} // namespace

TEST_CASE("gheap linux: its segments ask for huge pages, and those stay whole while more of the "
          "heap is used than free") {
  if (!has_huge_pages())
    SKIP("transparent huge pages are off");
  if (const char* const why = smaps_is_silent())
    SKIP(why);
  const auto blocks = fill<eager_heap>(16000, 4000); // some 63 MiB in 2 MiB segments
  const backing full = backing_of(blocks);
  std::printf("  %zu MiB resident, %zu MiB in huge pages, %zu of %zu mappings advised\n",
              full.resident / mib, full.huge / mib, full.advised, full.mappings);
  CHECK(full.resident >= 60 * mib);
  CHECK(full.all_advised());
  std::vector<std::byte*> kept;
  for (std::size_t i = 0; i < blocks.size(); ++i)
    if (i % 160 < 96) // six pages of ten, 16 blocks each: some in every segment
      kept.push_back(blocks[i]);
    else
      eager_heap::deallocate(blocks[i]);
  for (int i = 0; i < 100; ++i)
    eager_heap::collect();
  const backing sparse = backing_of(kept);
  CHECK(sparse.huge >= full.huge); // no huge page of a segment in use was split or went back
  CHECK_EQ(eager_heap::stats().store.returned, 0u);
  eager_heap::give_back();
  CHECK(eager_heap::stats().store.returned >= 20 * mib); // so much was free, and stayed
  for (std::byte* block : kept)
    eager_heap::deallocate(block);
  for (int i = 0; i < 100; ++i)
    eager_heap::collect();
  CHECK_EQ(eager_heap::stats().store.held, 0u);
  CHECK(eager_system::memory().mapped_bytes() < mib); // but the heap's own pages and its map
}

// The options a program gets, and each decommit counted: only one can split a huge page.
struct watched_provider : alloc::mmap_provider {
  static inline std::atomic<std::size_t> decommits{0};
  bool decommit(std::span<std::byte> pages) noexcept {
    ++decommits;
    return mmap_provider::decommit(pages);
  }
};
using watched_heap = system_heap<linux_heap_system<watched_provider>>;

TEST_CASE("gheap linux: under a steady load no huge page of a segment is split") {
  if (!has_huge_pages())
    SKIP("transparent huge pages are off");
  std::uint64_t random = 1;
  const auto next = [&](std::size_t below) {
    random = random * 6364136223846793005u + 1442695040888963407u;
    return static_cast<std::size_t>(random >> 33) % below;
  };
  std::vector<std::byte*> stay, replaced; // some of both in every segment
  const auto one = [&] {                  // 1 to 120 kB, so that pages empty all the time
    const std::size_t bytes = 1000 + next(119'000);
    auto* const block = static_cast<std::byte*>(watched_heap::allocate(bytes));
    REQUIRE(block != nullptr);
    std::memset(block, 0x5a, bytes);
    return block;
  };
  for (int i = 0; i < 1500; ++i)
    (i % 4 == 0 ? stay : replaced).push_back(one());
  const backing full = backing_of(stay);
  for (int step = 0; step < 30'000; ++step) {
    std::byte*& block = replaced[next(replaced.size())];
    watched_heap::deallocate(block);
    block = one();
    if (step % 100 == 0)
      watched_heap::collect();
  }
  const backing later = backing_of(stay);
  std::printf("  %zu MiB in huge pages, then %zu MiB\n", full.huge / mib, later.huge / mib);
  CHECK_EQ(watched_provider::decommits.load(), 0u);
  CHECK(later.huge >= full.huge);
  watched_heap::give_back();
  CHECK(watched_provider::decommits.load() > 0); // pages were free all along
  for (auto* const blocks : {&stay, &replaced})
    for (std::byte* const block : *blocks)
      watched_heap::deallocate(block);
}

TEST_CASE("gheap linux: a large block asks for huge pages, and goes back whole") {
  if (!has_huge_pages())
    SKIP("transparent huge pages are off");
  if (const char* const why = smaps_is_silent())
    SKIP(why);
  const auto blocks = fill<eager_heap>(1, 32 * mib);
  const backing full = backing_of(blocks);
  std::printf("  %zu MiB in huge pages, %zu of %zu mappings advised\n", full.huge / mib,
              full.advised, full.mappings);
  CHECK(full.all_advised());
  eager_heap::deallocate(blocks[0]);
  eager_heap::collect();
  CHECK_EQ(eager_heap::stats().store.held, 0u);
}

TEST_CASE("gheap linux: above its memory target free pages of segments in use go back") {
  if (const char* const why = smaps_is_silent())
    SKIP(why);
  const auto blocks = fill<frugal_heap>(16000, 4000);
  std::vector<std::byte*> kept;
  for (std::size_t i = 0; i < blocks.size(); ++i)
    if (i % 100 == 0)
      kept.push_back(blocks[i]);
    else
      frugal_heap::deallocate(blocks[i]);
  const std::size_t before = backing_of(kept).resident;
  for (int i = 0; i < 100; ++i)
    frugal_heap::collect();
  const std::size_t after = backing_of(kept).resident;
  std::printf("  %zu MiB resident, then %zu MiB\n", before / mib, after / mib);
  CHECK(frugal_heap::stats().store.returned > 0);
  CHECK(after + 16 * mib < before);
  bool whole = true;
  for (std::byte* block : kept) {
    whole = whole && block[0] == std::byte{0x5a} && block[3999] == std::byte{0x5a};
    frugal_heap::deallocate(block);
  }
  CHECK(whole);
}

TEST_CASE("gheap linux: memory given back waits a second for its next use") {
  general_heap::deallocate(general_heap::allocate(5 * mib));
  general_heap::collect();
  CHECK(general_heap::stats().store.cached >= 5 * mib);
  std::this_thread::sleep_for(std::chrono::milliseconds(1100));
  general_heap::collect();
  CHECK_EQ(general_heap::stats().store.cached, 0u);
}

TEST_CASE("gheap linux: the reserved-pool heap works, whatever the pool holds") {
  const auto blocks = fill<hugetlb_heap>(2000, 4000);
  const auto large = fill<hugetlb_heap>(1, 9 * mib);
  const store_stats now = hugetlb_heap::stats().store;
  std::printf("  %zu MiB held, %zu requests in smaller pages than asked for\n", now.held / mib,
              now.huge_refusals);
  CHECK(now.held >= 17 * mib);
  bool whole = true;
  for (std::byte* block : blocks) {
    whole = whole && block[3999] == std::byte{0x5a};
    hugetlb_heap::deallocate(block);
  }
  CHECK(whole);
  hugetlb_heap::deallocate(large[0]);
}

TEST_CASE("gheap linux: a program that Linux gives no memory ends and says what it asked for") {
  CHECK(testing::panics_saying( // more than a process has addresses
      "out of memory: general heap, 281474976710656 bytes",
      [] { (void)general_heap::allocate(std::size_t{1} << 48); }));
}

TEST_CASE("gheap linux: threads that come and go share it") {
  std::vector<void*> left(64);
  for (int round = 0; round < 20; ++round) {
    std::vector<std::thread> running;
    for (std::size_t i = 0; i < 4; ++i)
      running.emplace_back([&, i] {
        for (std::size_t at = i * 16; at < (i + 1) * 16; ++at) {
          general_heap::deallocate(left[at]); // of a thread that is gone
          left[at] = general_heap::allocate(at * 300);
        }
      });
    for (std::thread& one : running)
      one.join();
  }
  CHECK(general_heap::stats().heaps <= 5u);
  for (void* block : left)
    general_heap::deallocate(block);
}

TEST_CASE("gheap linux: a child forked while other threads allocate has a heap that works") {
  std::atomic<bool> stop{false};
  std::vector<std::thread> busy;
  for (int i = 0; i < 4; ++i)
    busy.emplace_back([&] {
      while (!stop.load()) {
        general_heap::deallocate(general_heap::allocate(3 * mib)); // the store's lock
        general_heap::collect();                                   // the list of heaps' too
      }
    });
  int bad = 0;
  for (int i = 0; i < 100 && bad == 0; ++i) {
    void* const mine = general_heap::allocate(500);
    const pid_t child = ::fork();
    if (child == 0) {
      ::alarm(20); // a lock nobody will release ends it, not the test's time limit
      general_heap::deallocate(mine);
      void* const large = general_heap::allocate(3 * mib);
      void* const small = general_heap::allocate(3000);
      const bool fine = large != nullptr && small != nullptr;
      general_heap::deallocate(large);
      general_heap::deallocate(small);
      general_heap::give_back();
      ::_exit(fine ? 0 : 1);
    }
    int status = 0;
    REQUIRE(::waitpid(child, &status, 0) == child);
    bad += status != 0;
    general_heap::deallocate(mine);
  }
  stop = true;
  for (std::thread& one : busy)
    one.join();
  CHECK_EQ(bad, 0);
}

TEST_CASE("gheap linux: each process draws other keys") {
  const hardened::seed one = linux_heap_system<alloc::mmap_provider>::keys();
  const hardened::seed other = linux_heap_system<alloc::mmap_provider>::keys();
  CHECK(one.k0 != other.k0);
  CHECK(one.k1 != other.k1);
}
