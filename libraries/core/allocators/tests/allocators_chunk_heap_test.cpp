// The page heap over chunks (decision 0113 items 3 and 4): growth by chunks, give-back of
// a wholly free chunk when another is held free, runs above half a chunk from the source,
// a refusing source, indexes from a base below the first chunk, and a give-back racing
// pops (deterministically, and under four threads; TSan runs the threaded case).
#include <vtr/allocators/chunk_heap.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/testing/testing.hpp>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <new>
#include <random>
#include <set>
#include <thread>
#include <vector>

using namespace vtr::alloc;

#define REQUIRE_EQ(a, b) REQUIRE((a) == (b))

namespace {

constexpr std::size_t chunk = 64 * 1024; // 16 pages: 15 for runs, orders 0 to 3 from chunks

// Memory for a span_provider of `chunks` chunks, aligned to a chunk.
struct region {
  static constexpr std::align_val_t at{chunk};
  explicit region(std::size_t chunks)
      : bytes(chunks * chunk), memory(static_cast<std::byte*>(::operator new(bytes, at))) {}
  ~region() { ::operator delete(memory, at); }
  region(const region&) = delete;
  region& operator=(const region&) = delete;
  std::span<std::byte> span() const { return {memory, bytes}; }
  std::size_t bytes;
  std::byte* memory;
};

// A chunk_source over a span_provider that records each call and can refuse, or answer
// with an address of its choosing.
struct recorder {
  explicit recorder(span_provider* p) : provider(p) {}
  span_provider* provider;
  bool refuse = false;
  void* answer = nullptr;                                 // when set, take returns it once instead
  std::vector<std::pair<std::size_t, std::size_t>> takes; // bytes, align
  std::vector<std::pair<void*, std::size_t>> gives;       // pointer, bytes
};
struct recording {
  recorder* rec = nullptr;
  void* take(std::size_t bytes, std::size_t align) noexcept {
    rec->takes.emplace_back(bytes, align);
    if (rec->refuse)
      return nullptr;
    if (void* a = rec->answer) {
      rec->answer = nullptr;
      return a;
    }
    auto got = rec->provider->allocate(bytes, align);
    return got ? got->data() : nullptr;
  }
  void give(void* p, std::size_t bytes) noexcept {
    rec->gives.emplace_back(p, bytes);
    if (rec->provider->contains({static_cast<std::byte*>(p), bytes}))
      rec->provider->deallocate({static_cast<std::byte*>(p), bytes}, page_bytes);
  }
};
static_assert(chunk_source<recording> && chunk_source<provider_chunks<span_provider>>);

template <class Sync = local>
using heap_of = chunk_page_heap<Sync, recording, chunk>;

std::byte* chunk_of(void* p) {
  return reinterpret_cast<std::byte*>(reinterpret_cast<std::uintptr_t>(p) & ~(chunk - 1));
}

// Takes single pages until `chunks` chunks are full; returns them in order.
template <class Heap>
std::vector<void*> fill(Heap& h, std::size_t chunks) {
  std::vector<void*> v;
  for (std::size_t i = 0; i < chunks * Heap::data_pages; ++i)
    v.push_back(h.allocate(page_bytes));
  return v;
}

} // namespace

TEST_CASE("chunk heap: takes a chunk aligned to its size on first use, and another when full") {
  region mem(8);
  span_provider sp(mem.span(), page_bytes, chunk);
  recorder rec(&sp);
  heap_of<> h(recording{&rec});
  CHECK_EQ(h.stats().chunks, 0u);
  const auto pages = fill(h, 1);
  CHECK_EQ(rec.takes.size(), 1u);
  CHECK_EQ(rec.takes[0].first, chunk);
  CHECK_EQ(rec.takes[0].second, chunk);
  std::set<void*> seen(pages.begin(), pages.end());
  CHECK_EQ(seen.size(), heap_of<>::data_pages);
  bool in_first_chunk = true;
  for (void* p : pages) // never the header page
    in_first_chunk = in_first_chunk && chunk_of(p) == chunk_of(pages[0]) && p != chunk_of(p);
  CHECK(in_first_chunk);
  void* next = h.allocate(page_bytes);
  REQUIRE(next);
  CHECK(chunk_of(next) != chunk_of(pages[0]));
  CHECK_EQ(rec.takes.size(), 2u);
  CHECK_EQ(h.stats().chunks, 2u);
}

TEST_CASE("chunk heap: a wholly free chunk goes back only when another is held free") {
  region mem(8);
  span_provider sp(mem.span(), page_bytes, chunk);
  recorder rec(&sp);
  heap_of<> h(recording{&rec});
  const auto a = fill(h, 1);
  const auto b = fill(h, 1);
  void* current = h.allocate(page_bytes); // a third chunk, the current one
  REQUIRE(current);
  CHECK_EQ(h.stats().chunks, 3u);
  for (void* p : a)
    h.deallocate(p, page_bytes);
  CHECK(rec.gives.empty()); // a is the spare
  CHECK_EQ(h.stats().chunks, 3u);
  for (void* p : b)
    h.deallocate(p, page_bytes);
  REQUIRE_EQ(rec.gives.size(), 1u);
  CHECK(rec.gives[0].first == chunk_of(b[0]));
  CHECK_EQ(rec.gives[0].second, chunk);
  CHECK_EQ(h.stats().chunks, 2u);
  CHECK_EQ(h.stats().given_back, 1u);
  // The current chunk wholly free stays: it is never given back.
  h.deallocate(current, page_bytes);
  CHECK_EQ(rec.gives.size(), 1u);
  // a's pages are served again, and none of b's.
  std::set<void*> again;
  for (std::size_t i = 0; i < heap_of<>::data_pages; ++i)
    again.insert(chunk_of(h.allocate(page_bytes)));
  CHECK(again.count(chunk_of(b[0])) == 0);
}

TEST_CASE("chunk heap: a spare taken back into use is replaced by the next wholly free chunk") {
  region mem(8);
  span_provider sp(mem.span(), page_bytes, chunk);
  recorder rec(&sp);
  heap_of<> h(recording{&rec});
  const auto a = fill(h, 1);
  const auto b = fill(h, 1);
  REQUIRE(h.allocate(page_bytes));
  for (void* p : a)
    h.deallocate(p, page_bytes);
  void* reused = h.allocate(page_bytes); // from a, the spare: no longer wholly free
  CHECK(chunk_of(reused) == chunk_of(a[0]));
  for (void* p : b)
    h.deallocate(p, page_bytes);
  CHECK(rec.gives.empty()); // b becomes the spare
  h.deallocate(reused, page_bytes);
  REQUIRE_EQ(rec.gives.size(), 1u); // a goes back: b is held free
  CHECK(rec.gives[0].first == chunk_of(a[0]));
}

TEST_CASE("chunk heap: a current chunk wholly free when it retires goes back") {
  region mem(8);
  span_provider sp(mem.span(), page_bytes, chunk);
  recorder rec(&sp);
  heap_of<> h(recording{&rec});
  const auto spare = fill(h, 1);
  std::vector<void*> used; // past half of the next chunk, the current one
  for (std::size_t i = 0; i < heap_of<>::chunk_pages / 2 + 2; ++i)
    used.push_back(h.allocate(page_bytes));
  for (void* p : spare)
    h.deallocate(p, page_bytes); // the spare
  for (void* p : used)
    h.deallocate(p, page_bytes); // wholly free, but its tail is still the bump's
  CHECK(rec.gives.empty());
  // A run of half a chunk does not fit the current chunk's tail: a new chunk is installed,
  // and the old one, its tail recycled, is wholly free.
  void* half = h.allocate(chunk / 2);
  REQUIRE(half);
  CHECK(chunk_of(half) != chunk_of(used[0]));
  REQUIRE_EQ(rec.gives.size(), 1u);
  CHECK(rec.gives[0].first == chunk_of(used[0]));
}

TEST_CASE("chunk heap: a chunk given back is taken again and serves every page once") {
  region mem(4);
  span_provider sp(mem.span(), page_bytes, chunk);
  recorder rec(&sp);
  heap_of<> h(recording{&rec});
  const auto a = fill(h, 1);
  const auto b = fill(h, 1);
  REQUIRE(h.allocate(page_bytes));
  for (void* p : a)
    h.deallocate(p, page_bytes);
  for (void* p : b)
    h.deallocate(p, page_bytes);
  REQUIRE_EQ(rec.gives.size(), 1u);
  // Use the spare and the rest of the current chunk, then grow: the provider hands b's
  // chunk out again (its free list), and the heap carves it afresh.
  std::set<void*> seen;
  bool distinct = true;
  for (std::size_t i = 0; i < 3 * heap_of<>::data_pages - 1; ++i) {
    void* p = h.allocate(page_bytes);
    REQUIRE(p);
    distinct = distinct && seen.insert(p).second;
    std::memset(p, 0x5a, page_bytes); // a header written over would show below
  }
  CHECK(distinct);
  CHECK_EQ(rec.takes.size(), 4u);
  CHECK(seen.count(b[0]) == 1);
  for (void* p : seen)
    h.deallocate(p, page_bytes);
  CHECK(h.allocate(page_bytes) != nullptr);
}

TEST_CASE("chunk heap: runs above half a chunk come from the source and go back to it") {
  region mem(8);
  span_provider sp(mem.span(), page_bytes, chunk);
  recorder rec(&sp);
  heap_of<> h(recording{&rec});
  void* half = h.allocate(8 * page_bytes); // order 3: half a chunk, from a chunk
  REQUIRE(half);
  CHECK_EQ(rec.takes.size(), 1u);
  void* big = h.allocate(9 * page_bytes); // order 4: a whole chunk, from the source
  REQUIRE(big);
  REQUIRE_EQ(rec.takes.size(), 2u);
  CHECK_EQ(rec.takes[1].first, chunk);
  CHECK_EQ(rec.takes[1].second, chunk);
  CHECK_EQ(h.stats().chunks, 1u);
  h.deallocate(big, 9 * page_bytes);
  REQUIRE_EQ(rec.gives.size(), 1u);
  CHECK(rec.gives[0].first == big);
  CHECK_EQ(rec.gives[0].second, chunk);
  void* aligned = h.allocate(page_bytes, 2 * chunk); // aligned past a chunk: order 5
  REQUIRE(aligned);
  CHECK_EQ(rec.takes.back().first, 2 * chunk);
  CHECK_EQ(reinterpret_cast<std::uintptr_t>(aligned) % (2 * chunk), 0u);
  void* untracked = h.allocate_untracked(9 * page_bytes); // more than half a chunk
  REQUIRE(untracked);
  CHECK_EQ(rec.takes.back().first, chunk);
  // Half a chunk or less comes from a chunk: the first is full, so a second.
  void* small = h.allocate_untracked(3 * page_bytes, 4 * page_bytes);
  REQUIRE(small);
  CHECK_EQ(reinterpret_cast<std::uintptr_t>(small) % (4 * page_bytes), 0u);
  CHECK_EQ(rec.takes.back().first, chunk);
  CHECK_EQ(h.stats().chunks, 2u);
}

TEST_CASE("chunk heap: a source that refuses is a null pointer, and the heap goes on") {
  region mem(2);
  span_provider sp(mem.span(), page_bytes, chunk);
  recorder rec(&sp);
  rec.refuse = true;
  heap_of<> h(recording{&rec});
  CHECK(h.allocate(page_bytes) == nullptr);
  CHECK(h.allocate(chunk) == nullptr);
  CHECK(h.allocate_untracked(page_bytes) == nullptr);
  CHECK_EQ(h.stats().refusals, 3u);
  rec.refuse = false;
  const auto pages = fill(h, 2); // both chunks of the region
  bool all = true;
  for (void* p : pages)
    all = all && p != nullptr;
  CHECK(all);
  CHECK(h.allocate(page_bytes) == nullptr); // the provider is out of memory: a value
  CHECK_EQ(h.stats().refusals, 4u);
  h.deallocate(pages[0], page_bytes);
  CHECK(h.allocate(page_bytes) == pages[0]); // a freed page serves again
}

TEST_CASE("chunk heap: pages are indexed from a base below the first chunk") {
  region mem(4);
  span_provider sp(mem.span(), page_bytes, chunk);
  auto low = sp.allocate(chunk, chunk); // the region's lowest chunk, held aside
  REQUIRE(low.has_value());
  recorder rec(&sp);
  heap_of<> h(recording{&rec});
  const auto first = fill(h, 1);
  CHECK(chunk_of(first[0]) > low->data());
  sp.deallocate(*low, chunk);
  // The next chunk the provider gives is the lower one: below the first install.
  const auto lower = fill(h, 1);
  CHECK(chunk_of(lower[0]) == low->data());
  for (void* p : lower)
    std::memset(p, 0x6b, page_bytes);
  for (void* p : lower)
    h.deallocate(p, page_bytes);
  for (void* p : first)
    h.deallocate(p, page_bytes);
  CHECK_EQ(h.stats().given_back, 0u); // the second chunk is current, the first the spare
  bool served = true;
  for (std::size_t i = 0; i < heap_of<>::data_pages; ++i)
    served = served && h.allocate(page_bytes) != nullptr;
  CHECK(served);
}

TEST_CASE("chunk heap: a chunk outside the index window goes back unread, as a refusal") {
  region mem(4);
  span_provider sp(mem.span(), page_bytes, chunk);
  recorder rec(&sp);
  heap_of<> h(recording{&rec});
  const auto pages = fill(h, 1); // the current chunk is full
  void* first = pages[0];
  REQUIRE(first);
  // 32 TiB above: past the 16 TiB of pages a 32-bit index names. Never mapped, so a read or
  // a write of it would crash the test.
  rec.answer = reinterpret_cast<void*>(reinterpret_cast<std::uintptr_t>(chunk_of(first)) +
                                       (std::uintptr_t{32} << 40));
  CHECK(h.allocate(page_bytes) == nullptr);
  REQUIRE_EQ(rec.gives.size(), 1u);
  CHECK(rec.gives[0].first ==
        reinterpret_cast<void*>(reinterpret_cast<std::uintptr_t>(chunk_of(first)) +
                                (std::uintptr_t{32} << 40)));
  CHECK_EQ(h.stats().refusals, 1u);
  CHECK(h.allocate(page_bytes) != nullptr); // the provider's next chunk serves
}

namespace {

// A concurrent policy whose compare-and-swap first runs a hook, once: it stands for another
// thread running between a pop's read of the head and its compare-and-swap. Mirrored in
// tests/allocators_family_test.cpp (`interleaved`): change both.
struct interleaved {
  static constexpr bool is_concurrent = true;
  static inline void (*hook)() = nullptr;
  template <class T>
  class atomic : public std::atomic<T> {
  public:
    using std::atomic<T>::atomic;
    bool compare_exchange_weak(T& expected, T desired, std::memory_order s,
                               std::memory_order f) noexcept {
      if (auto* h = hook) {
        hook = nullptr;
        h();
      }
      return std::atomic<T>::compare_exchange_weak(expected, desired, s, f);
    }
  };
};

} // namespace

// A pop reads the head (a page of chunk a); before its compare-and-swap, a deallocate
// frees a's last page and the give-back takes the stacks and gives a back. The pop's
// compare-and-swap must fail (the tag moved), and it must not hand out a page of a.
TEST_CASE("chunk heap: a pop racing a give-back never hands out the given chunk") {
  region mem(8);
  span_provider sp(mem.span(), page_bytes, chunk);
  recorder rec(&sp);
  using heap = chunk_page_heap<interleaved, recording, chunk>;
  heap h(recording{&rec});
  static heap* hp;
  static void* last;
  hp = &h;
  const auto spare = fill(h, 1);
  const auto a = fill(h, 1);
  REQUIRE(h.allocate(page_bytes)); // the current chunk
  for (void* p : spare)
    h.deallocate(p, page_bytes); // the spare
  for (std::size_t i = 1; i < a.size(); ++i)
    h.deallocate(a[i], page_bytes); // a's pages on the stack, but a[0]
  last = a[0];
  interleaved::hook = [] { hp->deallocate(last, page_bytes); };
  void* got = h.allocate(page_bytes);
  CHECK(interleaved::hook == nullptr); // the hook ran
  REQUIRE_EQ(rec.gives.size(), 1u);
  CHECK(rec.gives[0].first == chunk_of(a[0]));
  REQUIRE(got);
  CHECK(chunk_of(got) != chunk_of(a[0]));
}

TEST_CASE("chunk heap: four threads racing pops and give-backs hand out no page twice") {
  region mem(64);
  span_provider sp(mem.span(), page_bytes, chunk);
  recorder rec(&sp);
  chunk_page_heap<concurrent, recording, chunk> h(recording{&rec});
  std::atomic<bool> bad{false};
  std::vector<std::thread> threads;
  for (unsigned t = 0; t < 4; ++t)
    threads.emplace_back([&h, &bad, t] {
      std::mt19937 rng(t);
      struct run {
        void* p;
        std::size_t n;
        unsigned char stamp;
      };
      std::vector<run> live;
      for (int i = 0; i < 20000; ++i) {
        // Bursts up to 24 live runs, then down to none: chunks fill and empty again.
        const bool grow_now = (i / 500) % 2 == 0;
        if (live.empty() || (grow_now && live.size() < 24 && rng() % 4 != 0)) {
          const std::size_t n = page_bytes * (1 + rng() % 4);
          void* p = h.allocate(n);
          if (!p) {
            bad = true;
            return;
          }
          const auto stamp = static_cast<unsigned char>(t * 64 + i % 64);
          std::memset(p, stamp, 64);
          live.push_back({p, n, stamp});
        } else {
          const std::size_t k = rng() % live.size();
          const auto* bytes = static_cast<const unsigned char*>(live[k].p);
          for (int b = 0; b < 64; ++b)
            if (bytes[b] != live[k].stamp)
              bad = true;
          h.deallocate(live[k].p, live[k].n);
          live[k] = live.back();
          live.pop_back();
        }
      }
      for (auto& x : live)
        h.deallocate(x.p, x.n);
    });
  for (auto& th : threads)
    th.join();
  CHECK(!bad);
  CHECK(h.stats().given_back > 0);
  // Everything freed: the current chunk and at most one spare remain.
  CHECK(h.stats().chunks <= 2u);
  CHECK_EQ(h.stats().refusals, 0u);
}

TEST_CASE("chunk heap: the gauge counts the chunks' pages taken, held and free") {
  region mem(8);
  span_provider sp(mem.span(), page_bytes, chunk);
  recorder rec(&sp);
  heap_of<> h(recording{&rec});
  constexpr std::size_t pages = chunk / page_bytes; // 16: a header page and 15 for runs
  const auto is = [&](std::size_t taken, std::size_t held, std::size_t free) {
    const page_gauge g = h.gauge();
    CHECK_EQ(g.taken, taken);
    CHECK_EQ(g.held, held);
    CHECK_EQ(g.free, free);
  };
  is(0, 0, 0);
  void* one = h.allocate(page_bytes);
  is(pages, 1, pages - 2); // the rest of the chunk past the bump
  void* two = h.allocate(2 * page_bytes);
  is(pages, 3, pages - 4);
  h.deallocate(one, page_bytes); // on order 0's stack
  is(pages, 2, pages - 3);
  std::vector<void*> singles;
  for (std::size_t i = 0; i < pages - 3; ++i) // the stacked page, then the bump's to the end
    singles.push_back(h.allocate(page_bytes));
  is(pages, pages - 1, 0);
  singles.push_back(h.allocate(page_bytes)); // a second chunk
  is(2 * pages, pages, pages - 2);
  h.allocate_untracked(page_bytes); // untracked pages are held too
  is(2 * pages, pages + 1, pages - 3);
  void* big = h.allocate(9 * page_bytes); // above half a chunk: from the source, not counted
  REQUIRE(big);
  is(2 * pages, pages + 1, pages - 3);
  h.deallocate(big, 9 * page_bytes);
  h.deallocate(two, 2 * page_bytes);
  is(2 * pages, pages - 1, pages - 1);
  h.deallocate(singles[0], page_bytes); // two runs on order 0's stack: each walked
  h.deallocate(singles[1], page_bytes);
  is(2 * pages, pages - 3, pages + 1);
}

#if VTR_ALLOC_PAGE_CHUNK_BYTES > 0 && !VTR_ALLOC_PAGES_FROM_NEW
TEST_CASE("chunk heap: the system pages' gauge sees a run taken and given back") {
  void* warm = pages::allocate(page_bytes); // the system heap has a chunk
  REQUIRE(warm);
  const page_gauge before = system_pages_gauge();
  CHECK_EQ(before.taken, before.held + before.free + system_page_heap().stats().chunks);
  void* run = pages::allocate(4 * page_bytes);
  REQUIRE(run);
  const page_gauge during = system_pages_gauge();
  pages::deallocate(run, 4 * page_bytes);
  pages::deallocate(warm, page_bytes);
  CHECK_EQ(during.held, before.held + 4);
}
#endif
