// What the heaps share: the segment map, large blocks and the pages asked for them, the cache
// of memory on its way back with its delay and bounds, and the memory target.
#include "heap_fixture.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <vtr/gheap/segment_map.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace gheap_test;

namespace {

constexpr std::size_t mib = std::size_t{1} << 20, segment = 2 * mib;
using timed =
    gheap::heap_policy<alloc::concurrent, gheap::hardened, gheap::huge_page_shape, test_clock>;
using untimed = gheap::heap_policy<alloc::concurrent, gheap::hardened>;

// Sees two calls at once, and does what a test wants done during the next one.
struct watched_provider : recording_provider {
  std::function<void()> meanwhile;
  std::atomic<bool> inside{false}, overlapped{false};
  struct call {
    watched_provider& in;
    explicit call(watched_provider& provider) : in(provider) {
      if (in.inside.exchange(true))
        in.overlapped = true;
      else if (in.meanwhile)
        std::exchange(in.meanwhile, nullptr)();
    }
    ~call() { in.inside = false; }
    call(const call&) = delete;
    call& operator=(const call&) = delete;
  };
  auto allocate(std::size_t bytes, std::size_t align) noexcept {
    const call now(*this);
    return recording_provider::allocate(bytes, align);
  }
  auto allocate_huge(std::size_t bytes, std::size_t align, std::size_t page) noexcept {
    const call now(*this);
    return recording_provider::allocate_huge(bytes, align, page);
  }
  void deallocate(std::span<std::byte> run, std::size_t align) noexcept {
    const call now(*this);
    recording_provider::deallocate(run, align);
  }
  bool decommit(std::span<std::byte> pages) noexcept {
    const call now(*this);
    return recording_provider::decommit(pages);
  }
};

// Counts the atomic loads of whatever is made with it.
struct counting_sync {
  static inline std::size_t loads = 0;
  template <class T>
  struct atomic : std::atomic<T> {
    using std::atomic<T>::atomic;
    T load(std::memory_order order) const noexcept {
      ++loads;
      return std::atomic<T>::load(order);
    }
  };
};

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
      map.insert(base, word, provider);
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

TEST_CASE("gheap map: an entry just put farther than any before it is found") {
  recording_provider provider;
  std::mt19937_64 random(4);
  std::size_t lost = 0;
  for (int each = 0; each < 200; ++each) {
    gheap::segment_map<alloc::local, segment> map;
    for (int i = 0; i < 8; ++i) { // as many as the table inside the map takes
      const std::uintptr_t base = (random() % (std::uint64_t{1} << 20) + 1) * segment;
      if (map.find(base) == map.absent) {
        map.insert(base, 1, provider);
        lost += map.find(base) == map.absent;
      }
    }
  }
  CHECK_EQ(lost, 0u);
}

// A program with another allocator beside the heap asks for addresses that are not in it.
TEST_CASE("gheap map: a search for what is not there stays short after many entries went") {
  recording_provider provider;
  gheap::segment_map<counting_sync, segment> map;
  std::mt19937_64 random(5);
  std::vector<std::uintptr_t> live;
  std::uintptr_t next = segment;
  for (; live.size() < 1000; next += segment) {
    map.insert(next, 1, provider);
    live.push_back(next);
  }
  const auto mean_loads = [&] {
    constexpr std::size_t searches = 2000;
    const std::size_t before = counting_sync::loads;
    for (std::size_t i = 0; i < searches; ++i)
      CHECK_EQ(map.find((std::uintptr_t{1} << 40) + random() % (1u << 20) * segment), map.absent);
    return (counting_sync::loads - before) / searches;
  };
  CHECK(mean_loads() < 8);
  for (int step = 0; step < 20000; ++step, next += segment) {
    std::uintptr_t& one = live[random() % live.size()];
    map.erase(one);
    one = next;
    map.insert(one, 1, provider);
  }
  CHECK(mean_loads() < 100); // of 2048 places, no longer one of them never used
  std::size_t lost = 0;
  for (const std::uintptr_t base : live) {
    lost += map.find(base) == map.absent;
    map.erase(base);
  }
  CHECK_EQ(lost, 0u);
  map.release(provider);
}

TEST_CASE("gheap map: an insertion that finds no memory to grow ends the program") {
  recording_provider provider;
  provider.fail_after = 0;
  gheap::segment_map<alloc::local, segment> map;
  for (std::uintptr_t base = segment; base <= 8 * segment; base += segment)
    map.insert(base, base, provider); // half of the table inside the map
  const auto [ended, said] =
      testing::panics_with([&] { map.insert(9 * segment, 9 * segment, provider); });
  CHECK(ended);
  provider.fail_after = SIZE_MAX;
  map.insert(9 * segment, 9 * segment, provider);
  CHECK(said.find("out of memory: general heap, " + std::to_string(provider.held()) + " bytes") !=
        std::string::npos);
  for (std::uintptr_t at = segment; at <= 9 * segment; at += segment)
    CHECK_EQ(map.find(at), at);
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
    while (one.store.purge(16) == gheap::more::now) {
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
  CHECK(one.heap.collect() == gheap::more::later);
  CHECK_EQ(one.store.stats().cached, 14 * mib);
  void* const later = one.heap.allocate(10 * mib);
  one.heap.deallocate(later);
  test_clock::now += 1;
  CHECK(one.store.purge(1) == gheap::more::now); // the oldest first, one a call as asked
  CHECK_EQ(one.store.stats().cached, 16 * mib);
  CHECK(one.heap.collect(1) == gheap::more::later); // asked for no more than was due
  CHECK_EQ(one.store.stats().cached, 10 * mib);     // the later one's delay runs on
  CHECK_EQ(one.provider.held(), 10 * mib);
  test_clock::now += 50;
  CHECK(one.store.purge(1) == gheap::more::none);
  CHECK_EQ(one.provider.runs(), 0u);
}

TEST_CASE("gheap store: a provider without memory gets the cached back, the oldest first") {
  test_clock::now = 0;
  one_heap<timed> one({.purge_delay_ms = 50});
  for (const std::size_t bytes : {4 * mib, 6 * mib, 10 * mib}) // none serves the next
    one.heap.deallocate(one.heap.allocate(bytes));
  REQUIRE(one.store.stats().cached == 20 * mib);
  one.provider.refuse_one = one.provider.requests;
  void* const block = one.heap.allocate(16 * mib);
  CHECK_EQ(one.store.stats().cached, 16 * mib); // the 4 MiB went, and that was enough
  one.provider.fail_after = 0;
  CHECK(testing::panics_saying("out of memory: general heap, 33554432 bytes",
                               [&] { (void)one.heap.allocate(32 * mib); }));
  one.heap.deallocate(block);
}

TEST_CASE("gheap store: large blocks alone give back what has waited") {
  test_clock::now = 0;
  one_heap<timed> one({.purge_delay_ms = 50});
  one.heap.deallocate(one.heap.allocate(8 * mib));
  test_clock::now = 50;
  void* const other = one.heap.allocate(32 * mib);
  CHECK_EQ(one.store.stats().cached, 0u);
  one.heap.deallocate(other);
}

TEST_CASE("gheap store: an idle loop that heeds collect's answer returns all, in few calls") {
  test_clock::now = 0;
  one_heap<timed> one({.purge_delay_ms = 50});
  std::vector<void*> blocks;
  for (int i = 0; i < 7 * 31; ++i) // seven segments of 31 pages
    blocks.push_back(one.heap.allocate(mib / 16));
  void* const other_class = one.heap.allocate(100);
  for (void* block : blocks)
    one.heap.deallocate(block);
  one.heap.deallocate(other_class);
  int calls = 0, waits = 0;
  for (gheap::more left = gheap::more::now; left != gheap::more::none; ++calls) {
    REQUIRE(calls < 40);
    left = one.heap.collect();
    if (left == gheap::more::later) { // once for a kept page, once for the cache
      ++waits;
      test_clock::now += 50;
    }
  }
  CHECK_EQ(one.store.stats().held, 0u);
  CHECK_EQ(waits, 2);
  CHECK(calls <= 10);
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

// Whether another thread's call returned while the provider was in `slow_call`'s, and whether
// the provider was ever in two.
template <class SlowCall, class OtherCall>
static std::pair<bool, bool> during(watched_provider& provider, SlowCall slow_call,
                                    OtherCall other_call, std::chrono::milliseconds patience) {
  std::atomic<bool> started{false}, done{false};
  bool in_time = false;
  std::thread other;
  provider.meanwhile = [&] {
    other = std::thread([&] {
      started = true;
      other_call();
      done = true;
    });
    const auto end = std::chrono::steady_clock::now() + patience;
    while (!started || (!done && std::chrono::steady_clock::now() < end))
      std::this_thread::yield();
    in_time = done;
  };
  slow_call();
  REQUIRE(other.joinable());
  other.join();
  return {in_time, provider.overlapped};
}

TEST_CASE("gheap store: memory going back to the provider keeps nobody waiting who needs none") {
  test_clock::now = 0;
  watched_provider provider;
  gheap::segment_store<watched_provider, timed> store(provider, test_seed<timed>());
  gheap::heap heap(store);
  void* const one = store.allocate_large(segment, 0);
  store.deallocate_large(store.allocate_large(segment, 0));
  store.deallocate_large(one);
  CHECK_EQ(store.stats().cached, 2 * segment);
  void* const big = store.allocate_large(65 * mib, 0); // more than the cache keeps
  const auto [in_time, overlapped] = during(
      provider, [&] { store.deallocate_large(big); },
      [&] {
        heap.deallocate(heap.allocate(100)); // a segment from the cache
        store.deallocate_large(store.allocate_large(segment, 0));
        CHECK_EQ(store.stats().large_blocks, 0u);
      },
      std::chrono::seconds(10));
  CHECK(in_time);
  CHECK(!overlapped);
}

TEST_CASE("gheap store: the provider gets one call at a time, whichever they are") {
  test_clock::now = 0; // where it stays: what is cached waits
  watched_provider provider;
  gheap::segment_store<watched_provider, timed> store(provider, test_seed<timed>());
  const std::size_t uncached = 65 * mib;
  const auto waits = [&](auto slow_call, auto other_call) {
    const auto [in_time, overlapped] =
        during(provider, slow_call, other_call, std::chrono::milliseconds(50));
    return !in_time && !overlapped;
  };
  void* first = nullptr;
  void* second = nullptr;
  const auto take_first = [&] { first = store.allocate_large(uncached, 0); };
  const auto give_first = [&] { store.deallocate_large(first); };
  take_first();
  CHECK(waits(give_first, [&] { second = store.allocate_large(uncached, 0); }));
  CHECK(waits(take_first, [&] { store.deallocate_large(second); }));
  second = store.allocate_large(uncached, 0);
  CHECK(waits(give_first, [&] { store.return_pages({static_cast<std::byte*>(second), mib}); }));
  store.reuse_pages(mib);
  store.deallocate_large(second);
  take_first();
  CHECK(waits(give_first, [&] { // so that a fork finds the provider between calls
    store.lock();
    store.unlock();
  }));

  first = store.allocate_large(8 * mib, 0); // two runs for the cache
  store.deallocate_large(store.allocate_large(8 * mib, 0));
  give_first();
  std::vector<void*> blocks; // with `first` as many as the map's first table takes
  for (int i = 0; i < 7; ++i)
    blocks.push_back(store.allocate_large(segment, 0));
  recording_provider& all = provider;
  const std::size_t tables = store.stats().overhead;
  take_first();
  const std::size_t requests = all.requests;
  CHECK(waits(give_first, [&] {
    for (int i = 0; i < 2; ++i)
      blocks.push_back(store.allocate_large(8 * mib, 0));
  }));
  CHECK_EQ(all.requests, requests + 1); // the map's: the blocks were cached
  CHECK(store.stats().overhead > tables);
  for (void* const block : blocks)
    store.deallocate_large(block);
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
  CHECK(above->heap.collect() == gheap::more::none); // not offered again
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
