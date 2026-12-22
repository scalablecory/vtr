// What the heaps share: the segment map, large blocks and the pages asked for them, the cache
// of memory on its way back with its delay and bounds, and the memory target.
#include "heap_fixture.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <random>
#include <vector>
#include <vtr/gheap/segment_map.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace gheap_test;

namespace {

constexpr std::size_t mib = std::size_t{1} << 20, segment = 2 * mib;
using timed =
    gheap::heap_policy<alloc::concurrent, gheap::hardened, gheap::huge_page_shape, test_clock>;
using untimed = gheap::heap_policy<alloc::concurrent, gheap::hardened>;

} // namespace

TEST_CASE("gheap map: finds what is in it, and only that, as it grows and entries go") {
  recording_provider provider;
  gheap::segment_map<alloc::concurrent, segment> map;
  std::map<std::uintptr_t, std::uintptr_t> model;
  std::mt19937_64 random(3);
  std::size_t wrong = 0;
  for (int step = 0; step < 40000; ++step) {
    const std::uintptr_t base = (random() % 4096 + 1) * segment;
    const auto known = model.find(base);
    wrong += map.find(base) != (known == model.end() ? map.absent : known->second);
    if (known == model.end()) {
      const std::uintptr_t word = random() % 1000;
      REQUIRE(map.insert(base, word, provider));
      model.emplace(base, word);
    } else {
      REQUIRE(map.find(base) == known->second); // else erase looks for ever
      map.erase(base);
      model.erase(known);
    }
  }
  CHECK_EQ(wrong, 0u);
  CHECK_EQ(map.size(), model.size());
  CHECK_EQ(map.find(0), map.absent); // no segment is at 0 nor at the mark of a removed one
  CHECK(provider.runs() >= 8);       // the tables of 32 entries to 8192
  map.release(provider);
  CHECK_EQ(provider.runs(), 0u);
}

TEST_CASE("gheap map: an insertion that finds no memory to grow changes nothing") {
  recording_provider provider;
  provider.fail_after = 0;
  gheap::segment_map<alloc::local, segment> map;
  std::uintptr_t base = segment;
  while (map.insert(base, base, provider)) {
    REQUIRE(base < 100 * segment);
    base += segment;
  }
  CHECK_EQ(map.size(), std::size_t{8}); // half of the table inside the map
  for (std::uintptr_t at = segment; at < base; at += segment)
    CHECK_EQ(map.find(at), at);
  CHECK_EQ(map.find(base), map.absent);
  provider.fail_after = SIZE_MAX;
  CHECK(map.insert(base, 7, provider));
  CHECK_EQ(map.find(base), std::uintptr_t{7});
  CHECK_EQ(map.find(segment), segment);
  map.release(provider);
}

TEST_CASE("gheap store: a large block is whole huge pages where that wastes little") {
  one_heap<untimed> one;
  const auto usable = [&](std::size_t bytes) {
    void* const block = one.store.allocate_large(bytes, 0);
    REQUIRE(block != nullptr);
    CHECK_EQ(reinterpret_cast<std::uintptr_t>(block) % segment, 0u);
    const std::size_t has = one.store.large_bytes(block);
    one.store.deallocate_large(block);
    while (!one.store.purge(16)) {
    }
    return has;
  };
  CHECK_EQ(usable(mib + 1), mib + 4096);
  CHECK_EQ(usable(segment), segment);
  CHECK_EQ(usable(segment + 1), segment + 4096); // not two huge pages
  CHECK_EQ(usable(31 * mib), 32 * mib);
  one.provider.sizes = {4096};
  CHECK_EQ(usable(31 * mib), 31 * mib);
  one.provider.sizes = {4096, segment, std::size_t{64} * mib};
  CHECK_EQ(usable(63 * mib), 64 * mib);
  CHECK_EQ(usable(65 * mib), 66 * mib);
}

TEST_CASE("gheap store: huge pages refused are smaller ones, counted, never a failure") {
  one_heap<untimed> one;
  one.provider.refuse_huge = true;
  void* const block = one.heap.allocate(100);
  REQUIRE(block != nullptr);
  void* const large = one.heap.allocate(8 * mib);
  REQUIRE(large != nullptr);
  CHECK_EQ(one.store.stats().huge_refusals, 2u);
  CHECK_EQ(one.store.stats().refusals, 0u);
  one.heap.deallocate(large);
  one.heap.deallocate(block);
}

TEST_CASE("gheap store: a large block aligned beyond a segment goes back as it was taken") {
  one_heap<untimed> one;
  for (std::size_t align = segment; align <= 16 * mib; align *= 2) {
    void* const block = one.heap.allocate(100, align);
    REQUIRE(block != nullptr);
    CHECK_EQ(reinterpret_cast<std::uintptr_t>(block) % align, 0u);
    one.heap.deallocate(block, 100, align); // the provider checks the alignment it gets back
    one.store.purge(16);
  }
  CHECK_EQ(one.store.stats().held, 0u);
}

TEST_CASE("gheap store: memory given back serves the next request until its delay has passed") {
  test_clock::now = 1000;
  one_heap<timed> one({.purge_delay_ms = 50});
  void* const first = one.heap.allocate(8 * mib);
  one.heap.deallocate(first);
  CHECK_EQ(one.store.stats().cached, 8 * mib);
  CHECK(one.heap.allocate(7 * mib) == first); // up to a quarter larger than asked for
  CHECK_EQ(one.store.stats().large_bytes, 8 * mib);
  one.heap.deallocate(first);
  void* const smaller = one.heap.allocate(6 * mib);
  CHECK(smaller != first); // a third larger is too much
  one.heap.deallocate(smaller);
  test_clock::now += 49;
  one.heap.collect();
  CHECK_EQ(one.store.stats().cached, 14 * mib);
  void* const later = one.heap.allocate(10 * mib);
  one.heap.deallocate(later);
  test_clock::now += 1;
  CHECK(!one.store.purge(1)); // the oldest first, one a call as asked
  CHECK_EQ(one.store.stats().cached, 16 * mib);
  one.heap.collect();
  CHECK_EQ(one.store.stats().cached, 10 * mib); // the later one's delay runs on
  CHECK_EQ(one.provider.held(), 10 * mib);
  test_clock::now += 50;
  CHECK(one.store.purge(1));
  CHECK_EQ(one.provider.runs(), 0u);
}

TEST_CASE("gheap store: a cached large block never serves as a segment it does not fit") {
  one_heap<timed> one;
  // Runs a segment would fit in: one of its size but aligned otherwise, and one larger.
  void* const aligned = one.heap.allocate(segment, 4 * mib);
  void* const larger = one.heap.allocate(segment + mib / 4);
  one.heap.deallocate(aligned);
  one.heap.deallocate(larger);
  void* const block = one.heap.allocate(100);
  CHECK_EQ(one.store.stats().cached, segment + segment + mib / 4);
  one.heap.deallocate(block);
  one.heap.collect_all();
  void* const segment_sized = one.heap.allocate(segment);
  CHECK(segment_sized ==
        reinterpret_cast<void*>(reinterpret_cast<std::uintptr_t>(block) & ~(segment - 1)));
  one.heap.deallocate(segment_sized);
}

TEST_CASE("gheap store: a cached large block never serves a stricter alignment than it has") {
  one_heap<timed> one;
  std::vector<void*> blocks; // of which some are bound to be off a multiple of 16 MiB
  for (int i = 0; i < 8; ++i)
    blocks.push_back(one.heap.allocate(3 * mib));
  for (void* block : blocks)
    one.heap.deallocate(block);
  for (int i = 0; i < 8; ++i) {
    blocks[i] = one.heap.allocate(3 * mib, 16 * mib);
    CHECK_EQ(reinterpret_cast<std::uintptr_t>(blocks[i]) % (16 * mib), 0u);
  }
  for (void* block : blocks)
    one.heap.deallocate(block);
}

TEST_CASE("gheap store: the cache is bounded in bytes and in runs, the oldest going first") {
  test_clock::now = 0;
  one_heap<timed> one({.cache_bytes = 100 * mib});
  std::vector<void*> blocks;
  for (int i = 0; i < 5; ++i)
    blocks.push_back(one.heap.allocate(30 * mib));
  for (void* block : blocks)
    one.heap.deallocate(block);
  CHECK_EQ(one.store.stats().cached, 90 * mib);
  CHECK(one.heap.allocate(30 * mib) == blocks[4]);
  CHECK(one.heap.allocate(30 * mib) == blocks[3]);
  CHECK(one.heap.allocate(30 * mib) == blocks[2]);
  for (int i = 2; i < 5; ++i)
    one.heap.deallocate(blocks[i]);
  one.heap.deallocate(one.heap.allocate(101 * mib)); // more than all of it: never kept
  CHECK_EQ(one.store.stats().cached, 90 * mib);
  blocks.clear();
  for (int i = 0; i < 20; ++i)
    blocks.push_back(one.heap.allocate(mib + 1));
  for (void* block : blocks)
    one.heap.deallocate(block);
  CHECK_EQ(one.store.stats().cached, 16 * (mib + 4096));
}

TEST_CASE("gheap store: asked to, a heap gives back all it can, whatever the delay and target") {
  one_heap<timed> one;
  std::vector<void*> blocks;
  while (one.heap.stats().segments < 3)
    blocks.push_back(one.heap.allocate(mib / 16));
  for (std::size_t i = 1; i < blocks.size(); ++i)
    one.heap.deallocate(blocks[i]);
  one.heap.deallocate(one.heap.allocate(5 * mib));
  one.heap.collect_all();
  CHECK(one.store.stats().cached >= 5 * mib); // the delay has not passed
  CHECK_EQ(one.store.stats().returned, 0u);
  one.heap.give_back();
  CHECK_EQ(one.store.stats().cached, 0u);
  CHECK_EQ(one.store.stats().held, 2 * mib);
  CHECK_EQ(one.store.stats().returned, 30 * mib / 16); // but the header's page and the one in use
  CHECK_EQ(one.provider.decommitted, 30 * mib / 16);
  CHECK(one.heap.inconsistency() == nullptr);
  one.heap.deallocate(blocks[0]);
  one.heap.give_back();
  CHECK_EQ(one.store.stats().held, 0u);
  CHECK_EQ(one.store.stats().returned, 0u);
}

TEST_CASE("gheap store: above the memory target free pages of a segment in use go back") {
  // Two segments a little in use: 4 MiB held, 64 KiB pages.
  const auto run = [](std::size_t target, bool take_pages) {
    auto one = std::make_unique<one_heap<timed>>(gheap::store_options{.memory_target = target});
    one->provider.take_pages = take_pages;
    std::vector<void*> blocks;
    while (one->heap.stats().segments < 2)
      blocks.push_back(one->heap.allocate(mib / 16));
    for (std::size_t i = 1; i + 1 < blocks.size(); ++i)
      one->heap.deallocate(blocks[i]);
    for (int i = 0; i < 4; ++i)
      one->heap.collect();
    CHECK(one->heap.inconsistency() == nullptr);
    CHECK_EQ(one->store.stats().returned, one->provider.decommitted);
    CHECK_EQ(one->store.stats().held, 4 * mib);
    return std::pair(std::move(one), std::move(blocks));
  };
  auto [below, kept] = run(4 * mib, true);
  CHECK_EQ(below->provider.decommitted, 0u); // at the target is not above it
  below->heap.deallocate(kept.front());
  below->heap.deallocate(kept.back());

  auto [keeps, stay] = run(mib, false);
  CHECK_EQ(keeps->store.stats().returned, 0u);
  CHECK_EQ(keeps->provider.offers, 1u); // over two segments and four sweeps
  keeps->heap.deallocate(stay.front());
  keeps->heap.deallocate(stay.back());

  auto [above, blocks] = run(mib, true);
  const std::size_t returned = above->store.stats().returned;
  CHECK_EQ(returned, 60 * mib / 16); // all but the header's page and the one in use, of each
  CHECK(!above->heap.collect());     // not offered again
  CHECK_EQ(above->provider.decommitted, returned);
  void* const again = above->heap.allocate(16);
  CHECK_EQ(above->store.stats().returned, returned - mib / 16); // in use again
  above->heap.deallocate(again);
  above->heap.deallocate(blocks.front());
  above->heap.deallocate(blocks.back());
  above->heap.collect_all();
  CHECK_EQ(above->store.stats().returned, 0u); // the segments went back whole
  CHECK_EQ(above->store.stats().held, 0u);     // and past the cache
}
