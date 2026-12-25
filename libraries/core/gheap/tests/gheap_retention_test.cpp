// The bound on free memory a heap keeps in segments still in use: that it holds after a burst,
// whichever heap frees, and how few calls to the provider it takes.
#include "heap_fixture.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <random>
#include <vector>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace gheap_test;

namespace {

constexpr std::size_t mib = std::size_t{1} << 20, page = mib / 16, floor_bytes = 4 * mib;
constexpr std::size_t floor_pages = floor_bytes / page;
constexpr std::size_t full = 100 * 31; // blocks of a page each: 100 segments
using timed =
    gheap::heap_policy<alloc::concurrent, gheap::hardened, gheap::huge_page_shape, test_clock>;
using untimed = gheap::heap_policy<alloc::concurrent, gheap::hardened>;

// std::shuffle in one order for all: the standard libraries' own differ, and the counts here
// depend on it.
void shuffle(std::vector<void*>& blocks, std::mt19937_64& random) {
  for (std::size_t left = blocks.size(); left > 1; --left)
    std::swap(blocks[left - 1], blocks[random() % left]);
}

// One heap, and the blocks a program has of it.
template <class Policy = timed>
struct program : one_heap<Policy> {
  std::vector<void*> blocks;
  std::mt19937_64 random{7};

  explicit program(gheap::store_options options = {.heap_free_bytes = floor_bytes})
      : one_heap<Policy>(options) {
    test_clock::now = 1'000'000;
  }
  ~program() { shrink(0); }
  void grow(std::size_t count) {
    while (blocks.size() < count) {
      blocks.push_back(this->heap.allocate(page));
      REQUIRE(blocks.back() != nullptr);
    }
  }
  void shrink(std::size_t count) { // whichever go
    shuffle(blocks, random);
    for (; blocks.size() > count; blocks.pop_back())
      this->heap.deallocate(blocks.back());
  }
  // Free pages of segments in use that the provider has not been given back.
  [[nodiscard]] std::size_t kept() const {
    const auto now = this->heap.stats();
    return now.segments * 31 - now.pages - this->store.stats().returned / page;
  }
  // The bound holds but for what the last frees emptied, less than a run of the largest class.
  [[nodiscard]] bool bounded() const { return kept() < std::max(blocks.size(), floor_pages) + 16; }
};

} // namespace

TEST_CASE("gheap retention: after a burst a heap keeps no more free than it uses, or the floor") {
  program one;
  one.grow(full);
  one.shrink(full / 5);
  CHECK(one.heap.stats().segments * 31 > 4 * one.blocks.size()); // or there was nothing to bound
  CHECK(one.bounded());
  CHECK(one.heap.inconsistency() == nullptr);
  one.shrink(20);
  CHECK(one.bounded());
  CHECK(one.heap.inconsistency() == nullptr);
}

TEST_CASE("gheap retention: a load between full and half gives nothing back") {
  program one;
  one.grow(full);
  for (int round = 0; round < 10; ++round) {
    one.shrink(full * 11 / 20);
    one.grow(full);
  }
  CHECK_EQ(one.provider.offers, 0u);
}

TEST_CASE("gheap retention: a small heap below the floor gives nothing back") {
  program one;
  one.grow(2 * 31); // two segments: fewer pages than the floor
  one.shrink(1);
  CHECK(one.kept() > one.blocks.size());
  CHECK_EQ(one.provider.offers, 0u);
}

TEST_CASE("gheap retention: frees at the bound do not call the provider each") {
  program one;
  one.grow(full);
  while (one.provider.offers == 0)
    one.shrink(one.blocks.size() - 1);
  one.shrink(one.blocks.size() - 200);
  const std::size_t offers = one.provider.offers;
  for (int each = 0; each < 2000; ++each) {
    test_clock::now += 50; // slow, so that nothing is learned from it
    one.shrink(one.blocks.size() - 1);
    one.grow(one.blocks.size() + 1);
  }
  CHECK(one.provider.offers - offers <= 2000 / 50);
}

TEST_CASE("gheap retention: slow waves about the bound take a call or so each") {
  program one;
  one.grow(full);
  while (one.provider.offers == 0)
    one.shrink(one.blocks.size() - 1);
  const std::size_t crest = one.blocks.size(), offers = one.provider.offers;
  CHECK(one.kept() + 31 >= crest); // one segment's pages went, not all that were free
  for (int wave = 0; wave < 100; ++wave) {
    test_clock::now += 5000;
    one.shrink(crest - 100);
    one.grow(crest);
  }
  CHECK(one.provider.offers - offers <= 110);
}

TEST_CASE("gheap retention: segments with a few scattered free pages wait for emptier ones") {
  program one;
  one.grow(full);
  std::vector<std::vector<void*>> of(full / 31); // each segment's blocks, by address
  std::sort(one.blocks.begin(), one.blocks.end());
  for (std::size_t i = 0; i < full; ++i)
    of[i / 31].push_back(one.blocks[i]);
  one.blocks.clear();
  for (std::size_t i = 0; i < of.size(); ++i)
    for (std::size_t at = 0; at < 31; ++at) {
      const bool goes = i % 5 < 2 ? at % 10 == 5 : at >= 2; // 3 apart, or 29 in a row
      if (goes)
        one.heap.deallocate(of[i][at]);
      else
        one.blocks.push_back(of[i][at]);
    }
  CHECK(one.bounded());
  const std::size_t returned = one.store.stats().returned / page;
  CHECK(returned > 300);
  CHECK(one.provider.offers <= returned / 20);
}

TEST_CASE("gheap retention: freeing everything takes few calls for the pages freed") {
  program one({.cache_bytes = 0, .heap_free_bytes = floor_bytes}); // segments go at once
  one.grow(full);
  one.shrink(0);
  CHECK(one.heap.inconsistency() == nullptr);
  CHECK_EQ(one.heap.stats().segments, 1u); // of an empty page the class keeps
  CHECK(one.provider.offers > 0);
  CHECK(one.provider.offers <= full * 11 / 20); // a call for two blocks of one page
}

TEST_CASE("gheap retention: a program that swings fast stops paying for it") {
  program one;
  one.grow(full);
  std::size_t last = 0;
  for (int round = 0; round < 12; ++round) {
    last = one.provider.offers;
    one.shrink(full / 10);
    one.grow(full);
  }
  CHECK(last > 0);
  CHECK_EQ(one.provider.offers, last); // the last round's
  // And after a while of anything else the peak goes as it did at first.
  one.shrink(full / 10);
  CHECK(one.kept() > one.blocks.size());
  for (int second = 0; second < 15; ++second) {
    test_clock::now += 1000;
    for (int step = 0; step < 100; ++step)
      one.heap.collect();
  }
  CHECK(one.bounded());
  CHECK(one.heap.inconsistency() == nullptr);
}

// A heap that has learned to keep its peak, at a tenth of it.
static void swing_then_rest(program<>& one) {
  one.grow(full);
  for (int round = 0; round < 12; ++round) {
    one.shrink(full / 10);
    one.grow(full);
  }
  one.shrink(full / 10);
  REQUIRE(one.kept() > 2 * one.blocks.size());
}

TEST_CASE("gheap retention: an idle loop that heeds collect's answer comes down from a swing") {
  program one;
  swing_then_rest(one);
  int calls = 0, waits = 0;
  for (gheap::more left = gheap::more::now; left != gheap::more::none; ++calls) {
    REQUIRE(calls < 2000);
    left = one.heap.collect();
    if (left == gheap::more::later) {
      ++waits;
      test_clock::now += 1000;
    }
  }
  CHECK(one.bounded());
  CHECK(waits <= 16); // a halving each, of fewer than 2^13 pages, and the cache's
}

TEST_CASE("gheap retention: after an idle hour the first round comes down from a swing") {
  program one;
  swing_then_rest(one);
  test_clock::now += 3'600'000;
  for (int calls = 0; one.heap.collect() == gheap::more::now; ++calls)
    REQUIRE(calls < 2000);
  CHECK(one.bounded());
}

TEST_CASE("gheap retention: steady returns do not put off what a swing raised") {
  program one;
  swing_then_rest(one);
  // Many returns within each delay: with fewer, putting off is made up for before the end.
  while (one.blocks.size() > 100) {
    test_clock::now += 50;
    one.shrink(one.blocks.size() - 1);
  }
  CHECK(one.bounded());
}

TEST_CASE("gheap retention: what a swing raised comes down one step a delay") {
  program one;
  one.grow(full);
  for (int round = 0; round < 12; ++round) {
    one.shrink(full / 10);
    one.grow(full);
  }
  one.shrink(full * 4 / 10);
  const std::size_t offers = one.provider.offers;
  CHECK(one.kept() > one.blocks.size());
  test_clock::now += 1000;
  for (int step = 0; step < 1000; ++step)
    one.heap.collect();
  CHECK_EQ(one.provider.offers, offers); // the half that is left is enough
}

TEST_CASE("gheap retention: a program that fills again after a long time keeps the bound") {
  program one;
  for (int round = 0; round < 12; ++round) {
    one.grow(full);
    one.shrink(full / 10);
    CHECK(one.bounded());
    test_clock::now += 5000;
  }
}

TEST_CASE("gheap retention: giving back forgets the swing") {
  program<untimed> one; // no clock: nothing else does
  one.grow(full);
  for (int round = 0; round < 12; ++round) {
    one.shrink(full / 10);
    one.grow(full);
  }
  one.shrink(full / 10);
  CHECK(one.kept() > one.blocks.size());
  one.heap.give_back();
  one.grow(full);
  one.heap.give_back();
  one.shrink(full / 10);
  CHECK(one.bounded());
}

TEST_CASE("gheap retention: a provider that keeps its pages is asked once") {
  program one;
  one.provider.take_pages = false;
  one.grow(full);
  one.shrink(full / 10);
  CHECK_EQ(one.provider.offers, 1u);
  CHECK_EQ(one.store.stats().returned, 0u);
  CHECK(one.heap.inconsistency() == nullptr);
}

// As recording_provider, and says when compiled that it keeps its pages.
struct keeping_provider : recording_provider {
  static constexpr bool takes_pages = false;
};

TEST_CASE("gheap retention: over a provider that never takes pages a heap has no bound to keep") {
  keeping_provider provider;
  using store_type = gheap::segment_store<keeping_provider, timed>;
  store_type store(provider, test_seed<timed>(), {.memory_target = 0, .heap_free_bytes = 0});
  gheap::heap heap(store);
  CHECK(sizeof(heap) < sizeof(one_heap<timed>::heap_type));
  CHECK(sizeof(store) < sizeof(one_heap<timed>::store_type));
  std::vector<void*> blocks;
  for (std::size_t i = 0; i < full / 10; ++i)
    blocks.push_back(heap.allocate(page));
  for (; blocks.size() > 1; blocks.pop_back())
    heap.deallocate(blocks.back());
  heap.collect_all();
  heap.give_back();
  CHECK_EQ(provider.offers, 0u);
  CHECK(heap.inconsistency() == nullptr);
  heap.deallocate(blocks.back());
}

TEST_CASE("gheap retention: what other heaps freed is bounded once the owner collects") {
  program one;
  gheap::heap other(one.store);
  one.grow(full);
  shuffle(one.blocks, one.random);
  for (; one.blocks.size() > full / 10; one.blocks.pop_back())
    other.deallocate(one.blocks.back());
  other.collect(); // hands over the chain it holds
  CHECK_EQ(one.provider.offers, 0u);
  int calls = 0;
  for (; one.heap.collect() == gheap::more::now; ++calls)
    REQUIRE(calls < 1000);
  CHECK(one.bounded());
  CHECK(one.heap.inconsistency() == nullptr);
}

TEST_CASE("gheap retention: each of eight heaps keeps within its own bound") {
  recording_provider provider;
  gheap::segment_store<recording_provider, timed> store(
      provider, test_seed<timed>(), {.cache_bytes = 0, .heap_free_bytes = floor_bytes});
  using heap_type = gheap::heap<decltype(store)>;
  std::vector<std::unique_ptr<heap_type>> heaps;
  std::vector<std::vector<void*>> blocks(8);
  std::mt19937_64 random(3);
  for (auto& of_one : blocks) {
    heaps.push_back(std::make_unique<heap_type>(store));
    for (std::size_t i = 0; i < full / 5; ++i)
      of_one.push_back(heaps.back()->allocate(page));
  }
  std::size_t segments = 0;
  for (std::size_t i = 0; i < 8; ++i) {
    shuffle(blocks[i], random);
    for (; blocks[i].size() > 20; blocks[i].pop_back())
      heaps[i]->deallocate(blocks[i].back());
    segments += heaps[i]->stats().segments;
  }
  const auto now = store.stats();
  CHECK(segments > 8 * 10);
  // The headers' page of each segment, the blocks, and eight bounds.
  CHECK(now.held - now.returned <= (segments + 8 * 20 + 8 * (floor_pages + 16)) * page);
  for (std::size_t i = 0; i < 8; ++i)
    for (void* const block : blocks[i])
      heaps[i]->deallocate(block);
}
