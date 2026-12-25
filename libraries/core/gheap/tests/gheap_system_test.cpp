// The heap a program shares: a heap for each thread, given up at its exit and taken over, what
// a thread that is exiting may still do, the refusals, and the family's adapters over it. Each
// case has a system of its own, since nothing gives one back. TSan checks the threaded cases
// (linux-tsan).
#include "heap_fixture.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory_resource>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/std_adapter.hpp>
#include <vtr/gheap/heap_over.hpp>
#include <vtr/gheap/system_heap.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace gheap_test;

namespace {

constexpr std::size_t mib = std::size_t{1} << 20;

template <int Case>
struct test_system {
  using provider = recording_provider;
  using policy = gheap::heap_policy<alloc::concurrent, gheap::hardened>;
  // Never destroyed, as its heap never is.
  static provider& memory() noexcept {
    static provider* const one = new provider;
    return *one;
  }
  static policy::hardening::seed keys() noexcept { return test_seed<policy>(); }
};
template <int Case>
using shared_heap = gheap::system_heap<test_system<Case>>;

} // namespace

TEST_CASE("gheap system: nothing is taken from the system before the first allocation") {
  using heap = shared_heap<0>;
  CHECK(heap::collect() == gheap::more::none);
  CHECK_EQ(heap::stats().heaps, 0u);
  CHECK_EQ(heap::stats().store.held, 0u);
  CHECK_EQ(heap::footprint(), 0u);
  heap::deallocate(heap::allocate(100));
  CHECK_EQ(heap::stats().heaps, 1u);
}

TEST_CASE("gheap system: the footprint is what the system gave, tables too, less what went back") {
  using heap = shared_heap<16>;
  void* const small = heap::allocate(100);
  const std::size_t start = heap::footprint();
  CHECK(start > heap::stats().store.held); // the tables
  std::vector<void*> blocks;
  for (int i = 0; i < 2000; ++i)
    blocks.push_back(heap::allocate(4000));
  CHECK(heap::footprint() >= start + 4 * mib);
  for (std::size_t i = 0; i < blocks.size(); ++i)
    if (i % 500 != 0)
      heap::deallocate(blocks[i]);
  heap::give_back();
  const auto store = heap::stats().store;
  CHECK(store.returned > mib); // free pages between the blocks that stay
  CHECK_EQ(heap::footprint(), store.held + store.overhead - store.returned);
  for (std::size_t i = 0; i < blocks.size(); i += 500)
    heap::deallocate(blocks[i]);
  heap::deallocate(small);
}

namespace {
struct board_pages { // a plain provider: no page sizes, no decommit
  std::expected<std::span<std::byte>, alloc::alloc_error> allocate(std::size_t bytes,
                                                                   std::size_t align) noexcept {
    if (bytes > 32 * mib)
      return std::unexpected(alloc::alloc_error::out_of_memory);
    return alloc::pages_provider().allocate(bytes, align);
  }
  void deallocate(std::span<std::byte> run, std::size_t align) noexcept {
    alloc::pages_provider().deallocate(run, align);
  }
  static constexpr std::size_t page_size() noexcept { return 4096; }
};
struct board_entropy {
  static inline int draws = 0;
  static bool fill(std::span<std::byte> out) noexcept {
    ++draws;
    std::memset(out.data(), 0x5a, out.size());
    return true;
  }
};
struct no_entropy {
  static bool fill(std::span<std::byte>) noexcept { return false; }
};
} // namespace

TEST_CASE("gheap system: heap_over makes a heap of a plain provider and an entropy source") {
  using heap = gheap::heap_over<board_pages, board_entropy>;
  CHECK_EQ(board_entropy::draws, 0);
  void* const block = heap::allocate(5000);
  REQUIRE(block != nullptr);
  CHECK_EQ(board_entropy::draws, 1);
  std::memset(block, 1, 5000);
  CHECK(heap::allocate(33 * mib) == nullptr);
  CHECK(heap::footprint() >= 2 * mib);
  heap::deallocate(block);
  heap::give_back();
  CHECK(heap::footprint() < mib);
  using gheap::heap_over_detail::paged;
  CHECK(!alloc::may_take_pages<paged<board_pages>::type>);
  // One that can take pages back is used as it is, or it would never be asked to.
  CHECK(std::is_same_v<paged<recording_provider>::type, recording_provider>);
}

TEST_CASE("gheap system: heap_over without entropy panics at its first use") {
  CHECK(testing::panics([] { (void)gheap::heap_over<board_pages, no_entropy>::allocate(100); }));
}

TEST_CASE("gheap system: a dead thread's heap is taken over, with its blocks and frees") {
  using heap = shared_heap<1>;
  std::vector<void*> blocks(100);
  heap::deallocate(nullptr); // this thread's own heap, so that it takes over none
  for (int round = 0; round < 50; ++round) {
    std::thread([&] {
      for (void*& block : blocks) {
        if (block != nullptr)
          REQUIRE(*static_cast<int*>(block) == round - 1);
        heap::deallocate(block);
        block = heap::allocate(3000);
        std::memcpy(block, &round, sizeof round);
      }
    }).join();
    CHECK_EQ(heap::stats().store.segments, 1u); // each round's thread frees into its own heap
  }
  CHECK_EQ(heap::stats().heaps, 2u);
  for (void* block : blocks) // to a heap no thread has
    heap::deallocate(block);
  for (int i = 0; i < 4 && heap::stats().store.segments != 0; ++i)
    heap::collect(); // this thread's chain, then the other heap's pages
  CHECK_EQ(heap::stats().store.segments, 0u);
}

TEST_CASE("gheap system: heaps are bounded by the threads at a time, not all there were") {
  using heap = shared_heap<2>;
  constexpr int threads = 4;
  std::vector<std::atomic<std::uint64_t*>> slots(32);
  std::atomic<int> bad{0};
  for (int round = 0; round < 60; ++round) {
    std::vector<std::thread> running;
    for (int i = 0; i < threads; ++i)
      running.emplace_back([&, i] {
        for (std::uint64_t step = 0; step < 300; ++step) {
          auto* const block = static_cast<std::uint64_t*>(heap::allocate<256>());
          block[0] = step;
          block[31] = step;
          std::uint64_t* const old =
              slots[(step * 7 + static_cast<unsigned>(i)) % slots.size()].exchange(block);
          if (old != nullptr) {
            bad += old[0] != old[31];
            heap::deallocate<256>(old);
          }
        }
        heap::collect();
      });
    for (std::thread& one : running)
      one.join();
  }
  CHECK_EQ(bad.load(), 0);
  // A thread has its own, and in collect() one more that no other can take over meanwhile.
  CHECK(heap::stats().heaps <= std::size_t{2 * threads});
  for (auto& slot : slots)
    heap::deallocate(slot.load());
}

TEST_CASE("gheap system: a thread that is exiting still allocates, reallocates and frees") {
  using heap = shared_heap<3>;
  static std::atomic<int> failures{0}, runs{0};
  struct late {
    void* kept = nullptr;
    ~late() { // after the heap's own exit hook, which was registered later
      ++runs;
      char* block = static_cast<char*>(heap::allocate(100));
      failures += block == nullptr;
      std::strcpy(block, "still here");
      block = static_cast<char*>(heap::reallocate(block, 5000));
      failures += block == nullptr || std::strcmp(block, "still here") != 0;
      failures += heap::usable_size(block) < 5000;
      heap::deallocate(block);
      heap::deallocate(heap::allocate<64>());
      heap::deallocate(kept, 200, 0);
      heap::deallocate(heap::allocate(3 * mib));
    }
  };
  for (int i = 0; i < 3; ++i)
    std::thread([] {
      static thread_local late one;
      one.kept = nullptr; // constructs it first, so it goes last
      one.kept = heap::allocate(200);
    }).join();
  CHECK_EQ(runs.load(), 3);
  CHECK_EQ(failures.load(), 0);
  CHECK_EQ(heap::stats().heaps, 1u);
  CHECK_EQ(heap::stats().store.large_blocks, 0u);
  for (int i = 0; i < 4; ++i)
    heap::collect();
  CHECK_EQ(heap::stats().store.segments, 0u); // nothing was lost on the way
}

TEST_CASE("gheap system: what a thread has freed goes back to its owner at the exit, or after") {
  using heap = shared_heap<6>;
  struct late {
    void** moved = nullptr;
    ~late() { // on a heap borrowed for the call, since this thread's is gone
      if (moved != nullptr)
        *moved = heap::reallocate(*moved, 5000); // frees the old block
    }
  };
  for (const bool after : {false, true}) {
    void* mine = heap::allocate(3000);
    void* const other = heap::allocate(100);
    std::thread([&] {
      static thread_local late one;
      one.moved = after ? &mine : nullptr;
      heap::deallocate(heap::allocate(16)); // a heap, whose exit hook runs before `one` goes
      if (!after) {
        heap::deallocate(mine); // waits in this thread's hand until it exits
        mine = nullptr;
      }
    }).join();
    CHECK(heap::collect() == gheap::more::now); // the block is taken back at the first look
    heap::deallocate(mine);
    heap::deallocate(other);
    for (int i = 0; i < 6; ++i)
      heap::collect();
    CHECK_EQ(heap::stats().store.segments, 0u);
  }
}

TEST_CASE("gheap system: collect looks after every heap without a thread in turn") {
  using heap = shared_heap<7>;
  constexpr int threads = 3;
  std::vector<void*> blocks(threads);
  std::atomic<int> ready{0};
  std::vector<std::thread> running;
  for (void*& block : blocks)
    running.emplace_back([&] {
      block = heap::allocate(3000);
      ++ready;
      while (ready.load() != threads) // so that none takes over another's heap
        std::this_thread::yield();
    });
  for (std::thread& one : running)
    one.join();
  CHECK_EQ(heap::stats().heaps, 3u);
  for (void* block : blocks) {
    heap::deallocate(block);
    heap::deallocate(heap::allocate(100000)); // the slow path hands the block over
  }
  for (int i = 0; i < 4 * threads; ++i) // two looks at each, and one at this thread's own
    heap::collect();
  CHECK_EQ(heap::stats().store.segments, 0u);
}

TEST_CASE("gheap system: the list of heaps without a thread goes in turn, one put back first") {
  struct node {
    node* next_abandoned = nullptr;
  };
  gheap::abandoned_list<alloc::concurrent, node> list;
  node one, two;
  list.push_first(one); // on the empty list
  list.push(two);
  CHECK_EQ(list.count(), 2u);
  CHECK(list.pop() == &one);
  list.push_first(one);
  CHECK(list.pop() == &one);
  list.push(one);
  CHECK(list.pop() == &two);
  CHECK(list.pop() == &one);
  CHECK(list.pop() == nullptr);
  CHECK_EQ(list.count(), 0u);
}

TEST_CASE("gheap system: collect says now until this heap and all without a thread are done") {
  using heap = shared_heap<14>;
  constexpr std::size_t threads = 4, segments[threads] = {14, 6, 4, 2};
  std::vector<void*> blocks[threads]; // each a page, 31 to a segment
  std::atomic<std::size_t> ready{0}, leaves{0};
  std::vector<std::thread> running;
  for (std::size_t who = 0; who < threads; ++who)
    running.emplace_back([&, who] {
      for (std::size_t i = 0; i < segments[who] * 31; ++i)
        blocks[who].push_back(heap::allocate(mib / 16));
      ++ready;
      while (ready.load() != threads || leaves.load() < who) // gives its heap up in turn
        std::this_thread::yield();
    });
  for (std::thread& one : running) {
    one.join();
    ++leaves;
  }
  const auto rounds_end = [](int most) { // calls until the answer is another
    int calls = 1;
    gheap::more left = heap::collect();
    for (; left == gheap::more::now && calls <= most; ++calls)
      left = heap::collect();
    CHECK(left == gheap::more::none);
    return calls;
  };
  CHECK_EQ(rounds_end(100), 7 + 3 + 2 + 1);    // no heap of this thread's yet; two segments a call
  void* const mine = heap::allocate(mib / 16); // takes the first over, and a segment more
  for (int round = 0; round < 2; ++round)
    CHECK_EQ(rounds_end(100), 8);
  const std::size_t held = heap::stats().store.held;
  for (std::vector<void*>& of : blocks)
    for (std::size_t i = 31; i < 62; ++i) // of one segment of each, all
      heap::deallocate(std::exchange(of[i], nullptr));
  rounds_end(100);
  CHECK(heap::stats().store.held <= held - 3 * 2 * mib); // and out of the cache as well
  heap::deallocate(mine);
  for (const std::vector<void*>& of : blocks)
    for (void* block : of)
      heap::deallocate(block);
}

#ifndef _WIN32 // there the heap's hook goes last, so no thread allocates after it
TEST_CASE("gheap system: collect says later while a heap without a thread keeps an empty page") {
  using heap = shared_heap<15>;
  static void* left = nullptr;
  struct late {
    bool set = false;
    ~late() { left = heap::reallocate(heap::allocate(100), 5000); } // on the heap given up
  };
  std::thread([] {
    static thread_local late one;
    one.set = true;
    heap::deallocate(heap::allocate(16));
  }).join();
  CHECK_EQ(heap::stats().heaps, 1u);
  CHECK(heap::collect() == gheap::more::later);
  CHECK(heap::collect() == gheap::more::now); // the page went, and the rest is looked at again
  CHECK(heap::collect() == gheap::more::none);
  heap::deallocate(left);
}
#endif

TEST_CASE("gheap system: give_back asks this thread's heap and all without a thread at once") {
  using heap = shared_heap<9>;
  heap::give_back(); // nothing started
  CHECK_EQ(heap::stats().store.overhead, 0u);
  constexpr int threads = 3;
  std::vector<void*> blocks(threads);
  std::atomic<int> ready{0};
  std::vector<std::thread> running;
  for (void*& block : blocks)
    running.emplace_back([&] {
      block = heap::allocate(3000);
      ++ready;
      while (ready.load() != threads)
        std::this_thread::yield();
    });
  for (std::thread& one : running)
    one.join();
  heap::give_back(); // this thread has no heap, and needs none for it
  CHECK_EQ(heap::stats().heaps, 3u);
  CHECK_EQ(heap::stats().store.returned, 3 * 30 * mib / 16);
  void* const mine = heap::allocate(3000); // on a heap taken over
  heap::give_back();
  CHECK_EQ(heap::stats().store.returned, 3 * 30 * mib / 16);
  heap::deallocate(mine);
  for (void* block : blocks)
    heap::deallocate(block);
  heap::give_back(); // the frees handed over, and taken back by their heaps
  CHECK_EQ(heap::stats().store.held, 0u);
}

TEST_CASE("gheap system: any address is known for the heap's own or not") {
  using heap = shared_heap<10>;
  int elsewhere = 0;
  CHECK(!heap::owns(&elsewhere)); // before the heap has started
  auto* const small = static_cast<std::byte*>(heap::allocate(100));
  auto* const large = static_cast<std::byte*>(heap::allocate(3 * mib));
  std::thread([&] {
    CHECK(heap::owns(small));
    CHECK(heap::owns(small + 50));
    CHECK(heap::owns(large));
  }).join();
  CHECK_EQ(heap::stats().heaps, 1u); // asking makes none
  CHECK(!heap::owns(&elsewhere));
  CHECK(!heap::owns(nullptr));
  heap::deallocate(large);
  CHECK(!heap::owns(large));
  heap::deallocate(small);
}

TEST_CASE(
    "gheap system: what lies between a large block's end and the next segment is not its own") {
  using heap = shared_heap<13>;
  constexpr std::size_t segment = test_system<13>::policy::shape.segment_bytes;
  auto* const large = static_cast<std::byte*>(heap::allocate(1200 << 10));
  const std::size_t bytes = heap::usable_size(large);
  REQUIRE(bytes < segment); // or there is nothing between
  CHECK(heap::owns(large + bytes - 1));
  CHECK(!heap::owns(large + bytes));
  CHECK(!heap::owns(large + segment - 1));
  heap::deallocate(large);
}

TEST_CASE("gheap system: with no memory for a thread's heap it gets null, and its frees count") {
  using heap = shared_heap<4>;
  void* const small = heap::allocate(100);
  void* const large = heap::allocate(3 * mib);
  auto& provider = test_system<4>::memory();
  provider.fail_after = 0;
  std::thread([&] {
    CHECK(heap::allocate(100) == nullptr);
    CHECK(heap::reallocate(small, 1000) == nullptr);
    CHECK_EQ(heap::usable_size(small), 128u);
    heap::deallocate(small);
    heap::deallocate(large, 3 * mib, 0);
    heap::deallocate(nullptr);
  }).join();
  CHECK_EQ(heap::stats().heaps, 1u);
  CHECK_EQ(heap::stats().store.large_blocks, 0u);
  provider.fail_after = SIZE_MAX;
  for (int i = 0; i < 4; ++i)
    heap::collect();
  CHECK_EQ(heap::stats().store.segments, 0u);
}

TEST_CASE("gheap system: a thread refused a heap once has one of its own when memory is back") {
  using heap = shared_heap<11>;
  heap::deallocate(heap::allocate(100)); // this thread's
  auto& provider = test_system<11>::memory();
  std::thread([&] {
    provider.fail_after = 0;
    CHECK(heap::allocate(100) == nullptr);
    provider.fail_after = SIZE_MAX;
    void* const block = heap::allocate(100);
    CHECK(block != nullptr);
    std::thread([] { heap::deallocate(heap::allocate(100)); }).join();
    CHECK_EQ(heap::stats().heaps, 3u); // that one found none left lying
    heap::deallocate(block);
  }).join();
}

TEST_CASE("gheap system: between before_fork and after_fork no thread gets a lock") {
  using heap = shared_heap<12>;
  heap::deallocate(heap::allocate(100));
  // stats() takes the store's lock alone; collect(), on a thread with no heap, that of the
  // list of heaps without a thread, which is empty.
  heap::before_fork();
  std::atomic<bool> counted{false}, collected{false};
  std::thread counting([&] {
    (void)heap::stats();
    counted.store(true);
  });
  std::thread collecting([&] {
    heap::collect();
    collected.store(true);
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(30)); // they need microseconds
  CHECK(!counted.load());
  CHECK(!collected.load());
  heap::after_fork();
  for (int i = 0; i < 5000 && !(counted.load() && collected.load()); ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  CHECK(counted.load());
  CHECK(collected.load());
  if (!counted.load() || !collected.load()) { // for ever, and so would this thread's own exit
    std::fflush(nullptr);
    std::_Exit(1);
  }
  counting.join();
  collecting.join();
}

TEST_CASE("gheap system: misuse without a heap panics as with one") {
  using store_type = gheap::segment_store<recording_provider, test_system<8>::policy>;
  using heap_type = gheap::heap<store_type>;
  using testing::panics;
  one_heap<test_system<8>::policy> one;
  void* const block = one.heap.allocate(100);
  void* const freed = one.heap.allocate(100);
  one.heap.deallocate(freed);
  int elsewhere = 0;
  CHECK(panics([&] { heap_type::deallocate_unowned(one.store, freed); }));
  CHECK(panics([&] { heap_type::deallocate_unowned(one.store, &elsewhere); }));
  CHECK(panics([&] { heap_type::deallocate_unowned(one.store, block, 1000, 0); }));
  heap_type::deallocate_unowned(one.store, block, 100, 0);
}

TEST_CASE("gheap system: create, a standard container and a pmr one work over it") {
  using heap = shared_heap<5>;
  static_assert(alloc::allocator<heap>);
  static_assert(alloc::has_static_allocate<heap, 64, 8>);
  static_assert(std::is_empty_v<heap>);
  heap all;
  struct pair {
    std::uint64_t first, second;
  };
  pair* const made = alloc::create<pair>(all, 3u, 4u);
  REQUIRE(made != nullptr);
  CHECK_EQ(made->second, 4u);
  alloc::destroy(all, made);

  {
    std::vector<int, alloc::std_allocator<int, heap>> numbers;
    for (int i = 0; i < 100000; ++i) // through every class and into large blocks
      numbers.push_back(i);
    CHECK_EQ(numbers[99999], 99999);
  }
  {
    alloc::memory_resource_adapter<heap> resource;
    std::pmr::map<int, std::pmr::string> names(&resource);
    for (int i = 0; i < 1000; ++i)
      names.emplace(i, std::string(static_cast<std::size_t>(i), 'x'));
    CHECK_EQ(names.at(700).size(), 700u);
    CHECK(heap::stats().store.segments >= 1);
  }
  for (int i = 0; i < 4; ++i)
    heap::collect();
  CHECK_EQ(heap::stats().store.segments, 0u);
  CHECK_EQ(heap::stats().store.large_blocks, 0u);
}
