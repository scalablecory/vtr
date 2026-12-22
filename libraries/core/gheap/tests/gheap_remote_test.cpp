// Frees by other heaps than the owner: when a chain is handed over, how the owner finds the
// blocks again, and real threads at volume, whose memory orders TSan checks (linux-tsan). The
// interleavings are gheap_model_test's.
#include "heap_fixture.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <random>
#include <thread>
#include <vector>
#include <vtr/gheap/heap.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace gheap_test;

namespace {

using hard = gheap::heap_policy<alloc::concurrent, gheap::hardened>;
using plain = gheap::heap_policy<alloc::concurrent, gheap::no_hardening>;
using small = gheap::heap_policy<alloc::concurrent, gheap::hardened, gheap::small_shape>;

// The blocks `heap` still counts out once it has looked at all its pages.
template <class Heap>
std::size_t out_after_a_look(Heap& heap) {
  heap.collect(SIZE_MAX);
  return heap.stats().blocks;
}

} // namespace

TEST_CASE("gheap remote: a chain goes over at its length, for another page, or when asked") {
  one_heap<hard> one;
  gheap::heap other(one.store);
  constexpr std::size_t chain = decltype(other)::chain_blocks;
  std::vector<void*> blocks;
  for (std::size_t i = 0; i < 3 * chain; ++i)
    blocks.push_back(one.heap.allocate(64));
  std::size_t next = 0;
  for (; next < chain - 1; ++next)
    other.deallocate(blocks[next]);
  CHECK_EQ(out_after_a_look(one.heap), blocks.size()); // still in the other heap's hand
  other.deallocate(blocks[next++]);
  CHECK_EQ(out_after_a_look(one.heap), blocks.size() - chain);

  other.deallocate(blocks[next++]);
  CHECK_EQ(out_after_a_look(one.heap), blocks.size() - chain);
  void* const elsewhere = one.heap.allocate(1000);
  other.deallocate(elsewhere);
  CHECK_EQ(out_after_a_look(one.heap), blocks.size() - chain); // the 1000-byte one still is

  other.collect();
  CHECK_EQ(out_after_a_look(one.heap), blocks.size() - chain - 1);
  other.deallocate(blocks[next++]);
  void* const mine = other.allocate(5000); // its slow path
  CHECK_EQ(out_after_a_look(one.heap), blocks.size() - chain - 2);
  other.deallocate(mine);

  void* const big[] = {one.heap.allocate(40000), one.heap.allocate(40000)};
  other.deallocate(big[0]);
  other.deallocate(big[1]); // together more than a page
  CHECK_EQ(out_after_a_look(one.heap), blocks.size() - chain - 2);
  for (; next < blocks.size(); ++next)
    one.heap.deallocate(blocks[next]);
}

TEST_CASE("gheap remote: pages that were full serve again before the heap takes another") {
  one_heap<small> one;
  gheap::heap other(one.store);
  std::vector<void*> blocks;
  for (int i = 0; i < 40; ++i) // two to a page
    blocks.push_back(one.heap.allocate(2048));
  const std::size_t pages = one.heap.stats().pages;
  CHECK_EQ(pages, 20u);
  for (void* block : blocks)
    other.deallocate(block);
  for (void*& block : blocks)
    block = one.heap.allocate(2048);
  CHECK_EQ(one.heap.stats().pages, pages);
  CHECK_EQ(one.heap.stats().blocks, blocks.size());
  CHECK(one.heap.inconsistency() == nullptr);
  other.deallocate(blocks[0]); // of a full page, found by a look at the pages
  CHECK_EQ(out_after_a_look(one.heap), blocks.size()); // still in the other heap's hand
  other.flush();
  CHECK_EQ(out_after_a_look(one.heap), blocks.size() - 1);
  CHECK(one.heap.inconsistency() == nullptr);
  blocks[0] = one.heap.allocate(2048);
  CHECK_EQ(one.heap.stats().pages, pages);

  // A producer whose blocks are all freed elsewhere, at most ten out, settles at a size.
  for (void* block : blocks)
    one.heap.deallocate(block);
  std::vector<void*> ring(10);
  for (int i = 0; i < 5000; ++i) {
    void*& at = ring[static_cast<std::size_t>(i) % ring.size()];
    other.deallocate(at);
    at = one.heap.allocate(2048);
  }
  CHECK(one.heap.stats().pages <= 20u);
  for (void* block : ring)
    one.heap.deallocate(block);
}

// Each thread allocates on its own heap, leaves the blocks in slots all share, and frees what
// it finds there. A block given to two, or read before its writer's bytes, shows as a bad
// stamp (or to TSan).
template <class Policy>
static void exchange(std::uint32_t steps) {
  struct stamped {
    std::uint64_t bytes, stamp;
  };
  constexpr std::size_t threads = 4, slots = 64;
  recording_provider provider;
  gheap::segment_store<recording_provider, Policy> store(provider, test_seed<Policy>());
  using heap_type = gheap::heap<decltype(store)>;
  std::vector<std::unique_ptr<heap_type>> heaps;
  for (std::size_t i = 0; i < threads; ++i)
    heaps.push_back(std::make_unique<heap_type>(store));
  std::vector<std::atomic<stamped*>> shared(slots);
  std::atomic<std::uint64_t> bad{0};
  const auto free_one = [&](heap_type& heap, stamped* block, bool sized) {
    if (block == nullptr)
      return;
    auto* const last = reinterpret_cast<std::uint64_t*>(reinterpret_cast<std::byte*>(block) +
                                                        block->bytes - sizeof(std::uint64_t));
    if (block->stamp != (block->bytes ^ 0xabcdef) || (block->bytes >= 24 && *last != block->bytes))
      bad.fetch_add(1);
    const std::size_t bytes = block->bytes;
    block->stamp = 0;
    if (sized)
      heap.deallocate(block, bytes, 0);
    else
      heap.deallocate(block);
  };
  std::vector<std::thread> running;
  for (std::size_t i = 0; i < threads; ++i)
    running.emplace_back([&, i] {
      heap_type& heap = *heaps[i];
      std::mt19937 random(static_cast<std::uint32_t>(i + 1));
      for (std::uint32_t step = 0; step < steps; ++step) {
        const std::size_t bytes = random() % 512 == 0
                                      ? Policy::shape.segment_bytes // a large one
                                      : (std::size_t{16} << random() % 8) + random() % 4 * 8;
        auto* const block = static_cast<stamped*>(heap.allocate(bytes));
        if (block == nullptr) {
          bad.fetch_add(1);
          return;
        }
        auto* const last = reinterpret_cast<std::uint64_t*>(reinterpret_cast<std::byte*>(block) +
                                                            bytes - sizeof(std::uint64_t));
        *last = bytes;
        block->bytes = bytes;
        block->stamp = bytes ^ 0xabcdef;
        free_one(heap, shared[random() % slots].exchange(block, std::memory_order_acq_rel),
                 random() % 2 == 0);
        if (step % 256 == 0)
          heap.collect();
      }
    });
  for (std::thread& one : running)
    one.join();
  for (auto& slot : shared)
    free_one(*heaps[0], slot.load(), false);
  CHECK_EQ(bad.load(), 0u);
  for (auto& heap : heaps)
    heap->collect(0);
  for (auto& heap : heaps) {
    heap->collect_all();
    CHECK(heap->inconsistency() == nullptr);
    CHECK_EQ(heap->stats().blocks, 0u);
  }
  CHECK_EQ(store.stats().segments, 0u);
}

TEST_CASE("gheap remote: four threads free each other's blocks, large ones too") {
  exchange<hard>(60000);
  exchange<plain>(60000);
}

TEST_CASE("gheap remote: four threads free each other's blocks in small segments") {
  exchange<small>(60000); // segments and the map's entries come and go all the time
}

// A lookup needs no lock while the map grows under another thread's.
TEST_CASE("gheap remote: blocks are found while other threads fill and empty the map") {
  recording_provider provider;
  gheap::segment_store<recording_provider, small> store(provider, test_seed<small>());
  gheap::heap reader(store), writer(store);
  std::vector<void*> known;
  for (int i = 0; i < 8; ++i)
    known.push_back(reader.allocate(20000));
  std::atomic<bool> done{false};
  std::size_t wrong = 0, looks = 0;
  std::thread looking([&] {
    do {
      wrong += reader.usable_size(known[looks++ % known.size()]) != 20480;
    } while (!done.load(std::memory_order_relaxed));
  });
  for (int round = 0; round < 20; ++round) {
    std::vector<void*> many;
    for (int i = 0; i < 25 << (round % 5); ++i)
      many.push_back(writer.allocate(small::shape.segment_bytes));
    for (void* block : many)
      writer.deallocate(block);
  }
  done = true;
  looking.join();
  CHECK_EQ(wrong, 0u);
  for (void* block : known)
    reader.deallocate(block);
}
