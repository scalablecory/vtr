// The heap on one thread, in every policy: sizes and alignments, blocks that do not overlap,
// memory that goes back, and every point at which the provider can refuse. Its hardening is
// gheap_hardening_test's, its remote frees gheap_remote_test's.
#include "heap_fixture.hpp"

#include <algorithm>
#include <cstdint>
#include <random>
#include <vector>
#include <vtr/gheap/heap.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace gheap_test;

namespace {

using plain = gheap::heap_policy<alloc::local, gheap::no_hardening>;
using timed =
    gheap::heap_policy<alloc::concurrent, gheap::hardened, gheap::huge_page_shape, test_clock>;
constexpr std::size_t mib = std::size_t{1} << 20;

// A block out and the byte it is filled with.
struct live_block {
  std::byte* at;
  std::size_t bytes;
  std::size_t align;
  std::byte fill;
};

bool holds(const live_block& block, std::size_t bytes) {
  return std::all_of(block.at, block.at + bytes, [&](std::byte b) { return b == block.fill; });
}

// Allocations of random sizes and alignments, reallocations and frees of each form, the
// contents checked whenever a block is touched: two blocks that overlap show there.
template <class Heap>
void churn(Heap& heap, std::uint32_t seed, int steps) {
  std::mt19937 random(seed);
  std::vector<live_block> blocks;
  const auto size = [&] {
    const auto bits = random() % 22; // up to 2 MiB, small ones the likeliest
    return static_cast<std::size_t>(random() & ((1u << bits) - 1));
  };
  const auto make = [&] {
    live_block block{nullptr, size(), std::size_t{random() % 4 == 0 ? 1u << random() % 17 : 0u},
                     static_cast<std::byte>(random())};
    block.at = static_cast<std::byte*>(heap.allocate(block.bytes, block.align));
    REQUIRE(block.at != nullptr);
    CHECK_EQ(reinterpret_cast<std::uintptr_t>(block.at) %
                 alloc::resolve_alignment(block.bytes, block.align),
             0u);
    REQUIRE(heap.usable_size(block.at) >= block.bytes);
    std::fill_n(block.at, block.bytes, block.fill);
    blocks.push_back(block);
  };
  for (int step = 0; step < steps; ++step) {
    if (blocks.size() < 20 || (blocks.size() < 400 && random() % 2 == 0)) {
      make();
      continue;
    }
    std::swap(blocks[random() % blocks.size()], blocks.back());
    live_block& block = blocks.back();
    REQUIRE(holds(block, block.bytes));
    if (random() % 4 == 0) {
      const std::size_t bytes = size();
      auto* const moved = static_cast<std::byte*>(heap.reallocate(block.at, bytes, block.align));
      REQUIRE(moved != nullptr);
      block.at = moved;
      REQUIRE(holds(block, std::min(bytes, block.bytes)));
      block.bytes = bytes;
      std::fill_n(block.at, bytes, block.fill);
      continue;
    }
    if (random() % 2 == 0)
      heap.deallocate(block.at);
    else
      heap.deallocate(block.at, block.bytes, block.align);
    blocks.pop_back();
    if (step % 64 == 0) {
      heap.collect();
      const char* const wrong = heap.inconsistency();
      if (wrong != nullptr)
        std::printf("  %s\n", wrong);
      REQUIRE(wrong == nullptr);
      std::size_t out = 0;
      for (const live_block& one : blocks)
        out += reinterpret_cast<std::uintptr_t>(one.at) % Heap::policy::shape.segment_bytes != 0;
      CHECK_EQ(heap.stats().blocks, out);
    }
  }
  for (const live_block& block : blocks) {
    CHECK(holds(block, block.bytes));
    heap.deallocate(block.at);
  }
}

} // namespace

TEST_CASE("gheap classes: every size gets the smallest class that holds and aligns it") {
  every_policy([]<class Policy>() {
    using classes = gheap::size_classes<Policy::shape>;
    CHECK_EQ(classes::block_bytes(classes::count - 1), classes::largest);
    std::size_t wrong = 0;
    for (std::size_t align : {0u, 1u, 16u, 32u, 64u, 256u, 4096u})
      for (std::size_t bytes = 0; bytes <= classes::largest; bytes += bytes < 5000 ? 1 : 977) {
        const std::size_t cls = classes::class_of(bytes, align);
        const std::size_t need = alloc::resolve_alignment(bytes, align);
        wrong += classes::block_bytes(cls) < bytes || classes::block_align(cls) < need;
        if (classes::is_small(bytes, align))
          wrong += classes::small_class(bytes, align) != cls;
        for (std::size_t less = cls; less-- > 0 && classes::block_bytes(less) >= bytes;)
          wrong += classes::block_align(less) >= need;
      }
    CHECK_EQ(wrong, 0u);
    CHECK(!classes::serves(classes::largest + 1, 0));
    CHECK(!classes::serves(16, Policy::shape.page_bytes * 2));
    for (std::size_t cls = 0; cls < classes::count; ++cls) {
      const std::size_t run = classes::run_pages(cls) * Policy::shape.page_bytes;
      const std::size_t used = classes::run_capacity(cls) * classes::block_bytes(cls);
      wrong += used > run || run - used > run / 8 || used == 0;
      for (std::size_t offset = 0; offset < run; offset += 8)
        wrong += classes::starts_block(cls, offset) != (offset % classes::block_bytes(cls) == 0);
    }
    CHECK_EQ(wrong, 0u);
  });
}

TEST_CASE("gheap: blocks of every size and alignment are apart, keep their bytes and come back") {
  every_policy([]<class Policy>() {
    one_heap<Policy> one;
    churn(one.heap, 1, 12000);
    one.heap.collect_all();
    CHECK_EQ(one.heap.stats().segments, 0u);
    CHECK_EQ(one.store.stats().large_blocks, 0u);
    while (one.store.purge(16) == gheap::more::now) {
    }
    CHECK_EQ(one.store.stats().held, 0u);
    CHECK(one.provider.held() < 256 * 1024); // the map's tables, until the store goes
  });
}

TEST_CASE("gheap: a store gives back everything, its map included, when it is destroyed") {
  every_policy([]<class Policy>() {
    recording_provider provider;
    {
      using store_type = gheap::segment_store<recording_provider, Policy>;
      store_type store(provider, test_seed<Policy>());
      gheap::heap<store_type> heap(store);
      std::vector<void*> blocks;
      for (int i = 0; i < 100; ++i) // more than the map holds without the provider
        blocks.push_back(heap.allocate(Policy::shape.segment_bytes));
      for (void* block : blocks) {
        REQUIRE(block != nullptr);
        heap.deallocate(block);
      }
    }
    CHECK_EQ(provider.runs(), 0u);
  });
}

TEST_CASE("gheap: a request nothing can serve, or with a bad alignment, is refused") {
  one_heap<plain> one;
  CHECK(one.heap.allocate(SIZE_MAX) == nullptr);
  CHECK(one.heap.allocate(alloc::max_request + 1) == nullptr);
  CHECK(one.heap.allocate(16, alloc::max_request * 2) == nullptr);
  CHECK(one.heap.allocate(16, 48) == nullptr);
  CHECK_EQ(one.provider.requests, 0u);
  void* const block = one.heap.allocate(100);
  CHECK(one.heap.reallocate(block, 100, 48) == nullptr);
  CHECK(one.heap.reallocate(block, SIZE_MAX) == nullptr);
  one.heap.deallocate(nullptr);
  one.heap.deallocate(nullptr, 5, 0);
  CHECK_EQ(one.heap.stats().blocks, 1u);
  one.heap.deallocate(block);
}

TEST_CASE("gheap: each refusal of the provider is a null pointer and leaves the heap whole") {
  every_policy([]<class Policy>() {
    std::size_t reached = 0;
    for (std::size_t point = 0; point < 40; ++point) {
      one_heap<Policy> one;
      one.provider.fail_after = point;
      std::vector<void*> blocks;
      std::size_t refused = 0;
      for (int i = 0; i < 60; ++i) {
        void* const block = one.heap.allocate(i % 3 == 0 ? Policy::shape.segment_bytes : 9000);
        refused += block == nullptr;
        if (block != nullptr) {
          std::memset(block, 0x11, 9000);
          blocks.push_back(block);
        }
        REQUIRE(one.heap.inconsistency() == nullptr);
      }
      CHECK_EQ(one.store.stats().refusals, refused);
      CHECK_EQ(one.provider.granted, refused > 0 ? point : one.provider.requests);
      reached += refused > 0;
      one.provider.fail_after = SIZE_MAX; // it serves again as soon as there is memory
      blocks.push_back(one.heap.allocate(9000));
      blocks.push_back(one.heap.allocate(Policy::shape.segment_bytes));
      for (void* block : blocks) {
        REQUIRE(block != nullptr);
        one.heap.deallocate(block);
      }
    }
    CHECK(reached >= 20);
  });
}

TEST_CASE("gheap: a reallocation stays in place while the size suits and fails without loss") {
  one_heap<timed> one;
  auto* const block = static_cast<std::byte*>(one.heap.allocate(100));
  CHECK_EQ(one.heap.usable_size(block), 128u); // natural alignment: 64
  std::fill_n(block, 100, std::byte{7});
  CHECK(one.heap.reallocate(block, 127) == block);
  auto* const larger = static_cast<std::byte*>(one.heap.reallocate(block, 5000));
  CHECK(larger != block);
  CHECK(holds({larger, 100, 0, std::byte{7}}, 100));
  one.provider.fail_after = 0;
  CHECK(one.heap.reallocate(larger, 3 * mib) == nullptr);
  CHECK(holds({larger, 100, 0, std::byte{7}}, 100));
  one.provider.fail_after = SIZE_MAX;
  void* const large = one.heap.reallocate(larger, 3 * mib);
  REQUIRE(large != nullptr);
  CHECK(one.heap.reallocate(large, 2 * mib) == large);
  void* const small = one.heap.reallocate(large, 0); // a block of no bytes, not a free
  REQUIRE(small != nullptr);
  CHECK(small != large);
  CHECK_EQ(one.heap.stats().blocks, 1u);
  one.heap.deallocate(small);
}

TEST_CASE("gheap: a new page comes from the segment with the least room that has enough") {
  one_heap<plain> one;
  // Two segments of 31 pages, filled by one block a page or nearly.
  std::vector<void*> blocks;
  while (one.heap.stats().segments < 3)
    blocks.push_back(one.heap.allocate(mib / 16));
  const auto segment = [](void* block) {
    return reinterpret_cast<std::uintptr_t>(block) & ~(2 * mib - 1);
  };
  const std::uintptr_t first = segment(blocks.front()), last = segment(blocks.back());
  REQUIRE(first != last);
  one.heap.deallocate(blocks[3]); // one page of the first, while the last has thirty
  void* const other_class = one.heap.allocate(16);
  CHECK_EQ(segment(other_class), first);
  one.heap.deallocate(other_class);
  blocks.erase(blocks.begin() + 3);
  for (void* block : blocks)
    one.heap.deallocate(block);
}

TEST_CASE("gheap: a class's last empty page goes back once two sweeps found it empty") {
  one_heap<plain> one;
  one.heap.deallocate(one.heap.allocate(100));
  CHECK_EQ(one.heap.stats().pages, 1u);
  one.heap.collect();
  CHECK_EQ(one.heap.stats().pages, 1u);
  one.heap.deallocate(one.heap.allocate(100));     // used between: the count starts again
  CHECK(one.heap.collect() == gheap::more::later); // the page waits for its next use
  CHECK_EQ(one.heap.stats().pages, 1u);
  one.heap.collect();
  CHECK_EQ(one.heap.stats().segments, 0u);
  CHECK(one.heap.collect() == gheap::more::none);
}

TEST_CASE("gheap: collect says now until every segment was looked at since the last find") {
  one_heap<timed> one;
  one_heap<timed>::heap_type other(one.store);
  // Five segments of 31 pages with one block a page: the sweeps go round in their order.
  std::vector<void*> blocks;
  for (int i = 0; i < 5 * 31; ++i)
    blocks.push_back(one.heap.allocate(mib / 16));
  REQUIRE(one.heap.stats().segments == 5);
  for (int i = 0; i < 4; ++i)
    CHECK(one.heap.collect(1) == gheap::more::now);
  CHECK(one.heap.collect(1) == gheap::more::none);
  // The same from the next call on, wherever the block is that another heap gives back.
  for (int segment = 0; segment < 5; ++segment) {
    other.deallocate(blocks[static_cast<std::size_t>(segment) * 31]);
    other.flush();
    int calls = 1;
    for (; one.heap.collect(1) == gheap::more::now; ++calls)
      REQUIRE(calls < 20);
    CHECK(calls >= 6); // the find, and all five after it
    CHECK_EQ(one.heap.stats().blocks, static_cast<std::size_t>(5 * 31 - 1 - segment));
  }
  for (std::size_t i = 0; i < blocks.size(); ++i)
    if (i % 31 != 0)
      one.heap.deallocate(blocks[i]);
}

TEST_CASE("gheap: the heap is an allocator of the family, with its class chosen at compile time") {
  using heap_type = one_heap<plain>::heap_type;
  static_assert(alloc::allocator<heap_type>);
  static_assert(alloc::has_static_allocate<heap_type, 100, 8>);
  struct pair {
    std::uint64_t first, second;
  };
  one_heap<plain> one;
  pair* const made = alloc::create<pair>(one.heap, 3u, 4u);
  REQUIRE(made != nullptr);
  CHECK_EQ(made->second, 4u);
  CHECK_EQ(one.heap.usable_size(made), 16u);
  alloc::destroy(one.heap, made);
  void* const large = alloc::allocate<5 * mib>(one.heap);
  CHECK_EQ(one.store.stats().large_blocks, 1u);
  alloc::deallocate<5 * mib>(one.heap, large);
  CHECK_EQ(one.store.stats().large_blocks, 0u);
  CHECK_EQ(one.heap.stats().blocks, 0u);
}
