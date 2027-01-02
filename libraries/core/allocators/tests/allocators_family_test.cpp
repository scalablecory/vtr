// The allocator family (decision 0040): size classes, page heap, the bucketed pools and the per-CPU
// default pool with its remote-free inbox, the single-instance pool and the standard adapters. The
// threaded cases run under TSan and ASan in their presets. The default pool's chunk carver
// (detail/chunk_carver.hpp) is tested here directly.
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/detail/chunk_carver.hpp>
#include <vtr/allocators/limited.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/allocators/single_instance.hpp>
#include <vtr/allocators/std_adapter.hpp>
#include <vtr/testing/testing.hpp>

#include <atomic>
#include <cstring>
#include <map>
#include <memory>
#include <memory_resource>
#include <mutex>
#include <new>
#include <random>
#include <set>
#include <thread>
#include <vector>
#include <vtr/testing/panics.hpp>
#if defined(__GLIBC__)
#include <malloc.h> // malloc_usable_size
#endif

using namespace vtr::alloc;
using vtr::testing::panics_saying;

namespace {

// Counts what it hands out and gets back, and checks every deallocate names the size and
// alignment its block was allocated with (`mismatches`).
struct counting {
  std::atomic<long> live{0};
  std::atomic<long> allocations{0};
  std::atomic<std::size_t> bytes{0};
  std::atomic<long> mismatches{0};
  std::mutex m;
  std::map<void*, std::pair<std::size_t, std::size_t>> held;
  void* allocate(std::size_t n, std::size_t align = natural) noexcept {
    const std::size_t a = resolve_alignment(n, align);
    void* p = ::operator new(n, std::align_val_t{a}, std::nothrow);
    ++live;
    ++allocations;
    bytes += n;
    std::lock_guard g(m);
    held[p] = {n, a};
    return p;
  }
  void deallocate(void* p, std::size_t n, std::size_t align = natural) noexcept {
    --live;
    bytes -= n;
    {
      std::lock_guard g(m);
      auto it = held.find(p);
      const std::size_t a = resolve_alignment(n, align);
      if (it == held.end() || it->second != std::pair{n, a}) {
        ++mismatches; // and leaked: the size or alignment it was allocated with is not known
        return;
      }
      held.erase(it);
      ::operator delete(p, std::align_val_t{a});
    }
  }
};

// A source whose objects are references to a `counting`.
struct counting_ref {
  counting* c;
  void* allocate(std::size_t n, std::size_t a = natural) noexcept { return c->allocate(n, a); }
  void deallocate(void* p, std::size_t n, std::size_t a = natural) noexcept {
    c->deallocate(p, n, a);
  }
  bool operator==(const counting_ref&) const = default; // std_allocator compares them
};

bool aligned16(const void* p) { return reinterpret_cast<std::uintptr_t>(p) % 16 == 0; }
bool aligned_to(const void* p, std::size_t a) {
  return reinterpret_cast<std::uintptr_t>(p) % a == 0;
}

// Writes `stamp` over [p, p + n) and checks it is still there later: two live
// allocations sharing a byte would overwrite each other.
void fill(void* p, std::size_t n, unsigned char stamp) { std::memset(p, stamp, n); }
bool intact(const void* p, std::size_t n, unsigned char stamp) {
  const auto* b = static_cast<const unsigned char*>(p);
  for (std::size_t i = 0; i < n; ++i)
    if (b[i] != stamp)
      return false;
  return true;
}

// Aligned to 1 MiB, so where runs aligned to their sizes fall is the same on every run.
struct region {
  static constexpr std::align_val_t at{1 << 20};
  explicit region(std::size_t n) : bytes(n), mem(static_cast<std::byte*>(::operator new(n, at))) {}
  ~region() { ::operator delete(mem, at); }
  region(const region&) = delete;
  std::size_t bytes;
  std::byte* mem;
  std::span<std::byte> span() const { return {mem, bytes}; }
};

} // namespace

// ---------------------------------------------------------------- size classes

TEST_CASE("family: every size has the smallest bucket that holds it") {
  for (std::size_t i = 1; i < buckets::count; ++i) {
    CHECK(buckets::size(i) > buckets::size(i - 1));
    CHECK_EQ(buckets::size(i) % 16, 0u);
  }
  CHECK_EQ(buckets::size(0), 16u);
  CHECK_EQ(buckets::index(0), 0u);
  bool ok = true;
  for (std::size_t n = 1; n <= buckets::max_bytes; ++n) {
    const std::size_t b = buckets::index(n);
    ok &= b < buckets::count && buckets::size(b) >= n && (b == 0 || buckets::size(b - 1) < n);
    // Waste: under 16 bytes to 128, under a quarter above.
    ok &= n <= 128 ? buckets::size(b) - n < 16 : (buckets::size(b) - n) * 4 < n;
  }
  CHECK(ok);
  static_assert(buckets::index(129) == 8 && buckets::size(8) == 160);
  static_assert(buckets::index(256) == 11 && buckets::index(257) == 12);
}

// ---------------------------------------------------------------- page heap

TEST_CASE("family: page heap runs are powers of two, reused at their order") {
  region r(4 << 20);
  page_heap<> h(r.span());
  REQUIRE(h.capacity_pages() > 900);
  // The region is 1 MiB aligned and its side table takes one page, so the first page's
  // number is 1 modulo 256.
  void* a = h.allocate(1);
  void* b = h.allocate(3 * page_bytes); // order 2: four pages, aligned to 16 KiB
  void* c = h.allocate(page_bytes);
  REQUIRE(a && b && c);
  CHECK(aligned_to(a, page_bytes) && aligned_to(b, 4 * page_bytes));
  // Pages 1 and 2 were skipped to align b, and went to order 1's stack: c is fresh.
  CHECK_EQ(static_cast<std::byte*>(b) - static_cast<std::byte*>(a),
           static_cast<std::ptrdiff_t>(3 * page_bytes));
  CHECK_EQ(static_cast<std::byte*>(c) - static_cast<std::byte*>(b),
           static_cast<std::ptrdiff_t>(4 * page_bytes));
  CHECK_EQ(h.fresh_pages(), 8u);
  CHECK(h.allocate(2 * page_bytes) == static_cast<std::byte*>(a) + page_bytes); // the gap
  CHECK_EQ(h.fresh_pages(), 8u);
  fill(b, 4 * page_bytes, 0xb0);
  h.deallocate(b, 3 * page_bytes);
  CHECK(h.allocate(2 * page_bytes + 1) == b); // the same order: the freed run
  CHECK(h.allocate(page_bytes) != a);         // order 0 has nothing free: fresh
  h.deallocate(a, page_bytes);
  h.deallocate(c, page_bytes);
  CHECK(h.allocate(1) == c); // last in, first out
  CHECK(h.allocate(1) == a);
  CHECK_EQ(h.fresh_pages(), 9u);
}

TEST_CASE("family: page heap aligns runs to any power of two and recycles what it skips") {
  region r(4 << 20);
  page_heap<> h(r.span());
  // Sixteen pages aligned to 64 KiB: the first page is 1 modulo 256, so pages 0 to 14
  // are skipped, and go to the stacks as runs of 1, 2, 4 and 8 pages.
  void* big = h.allocate(page_bytes, 64 * 1024);
  REQUIRE(big);
  CHECK(aligned_to(big, 64 * 1024));
  const std::size_t fresh = h.fresh_pages();
  CHECK_EQ(fresh, 15u + 16u);
  std::set<void*> gap;
  for (std::size_t pages : {1u, 2u, 4u, 8u}) {
    void* p = h.allocate(pages * page_bytes);
    REQUIRE(p);
    CHECK(p < big);
    CHECK(aligned_to(p, pages * page_bytes));
    gap.insert(p);
  }
  CHECK_EQ(gap.size(), 4u);
  CHECK_EQ(h.fresh_pages(), fresh); // all four from the skipped pages
  h.deallocate(big, page_bytes, 64 * 1024);
  CHECK(h.allocate(16 * page_bytes) == big); // the same order: 16 pages
  CHECK(panics_saying("valid_alignment", [&] { (void)h.allocate(page_bytes, 3); }));
  static_assert(page_heap<>::order_of(1, 64 * 1024) == 4 && page_heap<>::order_of(1, 64) == 0);
}

TEST_CASE("family: page heap untracked pages are aligned, and a full heap ends the program") {
  region r(1 << 20);
  page_heap<local> h(r.span());
  const std::size_t cap = h.capacity_pages();
  void* p = h.allocate_untracked(10, 64 * 1024);
  REQUIRE(p);
  CHECK_EQ(reinterpret_cast<std::uintptr_t>(p) % (64 * 1024), 0u);
  CHECK(panics_saying("valid_alignment", [&] { (void)h.allocate_untracked(10, 3); }));
  CHECK(panics_saying("out of memory: page heap, 1048576 bytes",
                      [&] { (void)h.allocate_untracked(1 << 20); })); // the heap's own page is gone
  while (h.fresh_pages() < cap)
    (void)h.allocate(page_bytes);
  CHECK(panics_saying("out of memory: page heap, 4096 bytes", [&] {
    for (std::size_t i = 0; i <= cap; ++i) // what the alignment skipped is there still
      (void)h.allocate(1);
  }));
  CHECK(panics_saying("out of memory: page heap, ", // past the largest order
                      [&] { (void)h.allocate(SIZE_MAX / 4 + 1); }));
  page_heap<> empty;
  CHECK(panics_saying("out of memory: page heap, 4096 bytes", [&] { (void)empty.allocate(1); }));
  std::byte tiny[100];
  page_heap<> too_small(tiny);
  CHECK_EQ(too_small.capacity_pages(), 0u);
}

// A concurrent policy whose compare-and-swap first runs a hook, once: it stands for another
// thread running between a pop's read of the head and its compare-and-swap.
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

// CA-8: the head's tag. A pop reads A and A's link B; another thread pops A, pops B and
// pushes A back; the head is A again, but B is now in use. Without the tag the first
// pop's compare-and-swap succeeds and makes B the head, so B is handed out twice.
TEST_CASE("family: page heap pop survives an A-B-A between its read and its compare-and-swap") {
  region r(1 << 20);
  static page_heap<interleaved>* heap;
  page_heap<interleaved> h(r.span());
  heap = &h;
  void* a = h.allocate(page_bytes);
  void* b = h.allocate(page_bytes);
  REQUIRE(a && b);
  h.deallocate(b, page_bytes);
  h.deallocate(a, page_bytes); // the stack: a, then b
  static void* held_b;
  interleaved::hook = [] {
    void* x = heap->allocate(page_bytes); // a
    held_b = heap->allocate(page_bytes);  // b, kept
    heap->deallocate(x, page_bytes);      // a again on top
  };
  void* first = h.allocate(page_bytes); // the interrupted pop
  CHECK(interleaved::hook == nullptr);  // the hook ran
  CHECK(held_b == b);
  CHECK(first == a);
  void* next = h.allocate(page_bytes);
  CHECK(next != b); // b is still held by the "other thread"
  CHECK(next != first);
}

TEST_CASE("family: page heap under four threads hands out no page twice") {
  region r(64 << 20);
  page_heap<> h(r.span());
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
        if (live.size() < 8 && (live.empty() || rng() % 2)) {
          const std::size_t n = page_bytes * (1 + rng() % 4);
          void* p = h.allocate(n);
          if (!p) {
            bad = true;
            return;
          }
          const auto stamp = static_cast<unsigned char>(t * 64 + i % 64);
          fill(p, 64, stamp); // the first bytes of each page run are enough to collide on
          live.push_back({p, n, stamp});
        } else {
          const std::size_t k = rng() % live.size();
          if (!intact(live[k].p, 64, live[k].stamp))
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
  // Reuse works: at most 8 live runs of at most 4 pages per thread at any time, so fresh
  // pages are bounded by what every order's stacks can hold, not by 80,000 allocations.
  CHECK(h.fresh_pages() <= 4 * 8 * 4 * 3);
}

// ---------------------------------------------------------------- chunk carver

TEST_CASE("family: the chunk carver bumps within chunks, gives large requests their own, "
          "frees all") {
  counting c;
  {
    pool_detail::chunk_carver<counting_ref, local> a(counting_ref{&c}, {.chunk_bytes = 4096});
    void* x = a.allocate(1);
    void* y = a.allocate(17, 16); // alignment 16 asked for: no padding after x
    REQUIRE(x && y);
    CHECK(aligned16(x) && aligned16(y));
    CHECK_EQ(static_cast<std::byte*>(y) - static_cast<std::byte*>(x), 16);
    CHECK_EQ(a.chunks(), 1u);
    for (int i = 0; i < 100; ++i)
      CHECK(a.allocate(100) != nullptr);
    CHECK(a.chunks() >= 3u);
    const std::size_t before = a.chunks();
    void* big = a.allocate(3000); // over half a chunk's payload
    REQUIRE(big);
    fill(big, 3000, 1);
    CHECK_EQ(a.chunks(), before + 1);
    void* next = a.allocate(16); // still from the current shared chunk
    CHECK(next != nullptr);
    CHECK_EQ(a.chunks(), before + 1);
    a.deallocate(x, 1); // nothing
    CHECK_EQ(c.live.load(), static_cast<long>(a.chunks()));
  }
  CHECK_EQ(c.live.load(), 0); // the destructor returned every chunk
  CHECK_EQ(c.bytes.load(), 0u);
  CHECK_EQ(c.mismatches.load(), 0); // each with the size and alignment it was taken with
}

// An aligned request takes exactly the padding its address needs from an unaligned bump
// pointer, and the next allocation follows the block directly (no worst-case reserve).
template <class Arena>
void check_prepadding() {
  Arena a;
  auto* p = static_cast<std::byte*>(a.allocate(16, 16));
  REQUIRE(p);
  // Move the bump pointer off 256 alignment, whatever the chunk's.
  const auto at = reinterpret_cast<std::uintptr_t>(p) + 16;
  if (at % 256 == 0)
    REQUIRE(a.allocate(16, 16));
  auto* q = static_cast<std::byte*>(a.allocate(32, 256));
  REQUIRE(q);
  CHECK(aligned_to(q, 256));
  CHECK(q - p < 16 + 16 + 256); // at most the 16-byte block(s) and align - 16 of padding
  auto* r = static_cast<std::byte*>(a.allocate(16, 16));
  CHECK(r == q + 32);
}

TEST_CASE("family: the chunk carver prepads an unaligned bump pointer exactly") {
  check_prepadding<pool_detail::chunk_carver<pages, concurrent>>();
  check_prepadding<pool_detail::chunk_carver<pages, local>>();
}

TEST_CASE("family: the chunk carver ends the program at a size that it cannot round") {
  counting c;
  pool_detail::chunk_carver<counting_ref, local> a(counting_ref{&c}, {.chunk_bytes = 4096});
  CHECK(panics_saying("out of memory: pool chunks, ", [&] { (void)a.allocate(SIZE_MAX); }));
}

TEST_CASE("family: chunk carver chunks aligned to their size name their owner") {
  counting c;
  int owner_tag = 0;
  pool_detail::chunk_carver<counting_ref, local> a(
      counting_ref{&c}, {.chunk_bytes = 8192, .aligned_chunks = true, .owner = &owner_tag});
  for (int i = 0; i < 300; ++i) {
    void* p = a.allocate(1 + static_cast<std::size_t>(i) % 500);
    REQUIRE(p);
    CHECK(decltype(a)::chunk_owner(p, 8192) == &owner_tag);
  }
}

TEST_CASE("family: a concurrent chunk carver under four threads hands out no byte twice") {
  counting c;
  {
    pool_detail::chunk_carver<counting_ref> a(counting_ref{&c}, {.chunk_bytes = 16384});
    std::atomic<bool> bad{false};
    std::vector<std::thread> threads;
    for (unsigned t = 0; t < 4; ++t)
      threads.emplace_back([&a, &bad, t] {
        std::mt19937 rng(t + 10);
        std::vector<std::pair<void*, std::size_t>> mine;
        for (int i = 0; i < 20000; ++i) {
          const std::size_t n = 1 + rng() % 600;
          void* p = a.allocate(n);
          if (!p || !aligned16(p)) {
            bad = true;
            return;
          }
          fill(p, n, static_cast<unsigned char>(t + 1));
          mine.emplace_back(p, n);
        }
        for (auto [p, n] : mine)
          if (!intact(p, n, static_cast<unsigned char>(t + 1)))
            bad = true;
      });
    for (auto& th : threads)
      th.join();
    CHECK(!bad);
    CHECK(a.chunks() > 4u);
    CHECK_EQ(c.live.load(), static_cast<long>(a.chunks()));
  }
  CHECK_EQ(c.live.load(), 0);
}

// ---------------------------------------------------------------- bucket pool

TEST_CASE("family: bucket pool reuses freed blocks by bucket, and sends large ones to pages") {
  counting c;
  pool_detail::chunk_carver<counting_ref, local> a(counting_ref{&c});
  bucket_pool<allocator_ref<decltype(a)>> p(a);
  void* x = p.allocate(100); // natural alignment, 64: the 128-byte bucket
  void* y = p.allocate<128>();
  REQUIRE(x && y);
  CHECK(aligned_to(x, 64) && aligned_to(y, 64));
  p.deallocate(x, 100);
  CHECK(p.allocate<100>() == x); // the same bucket, at compile time
  p.deallocate<128>(y);
  CHECK(p.allocate(97) == y);
  CHECK(p.allocate(200) != y); // another bucket: carved
  CHECK_EQ(p.stats().carved, 3u);
  void* t = p.allocate(100, 8); // alignof 8 asked for: the 112-byte bucket, carved
  REQUIRE(t);
  CHECK_EQ(p.stats().carved, 4u);
  p.deallocate(t, 100, 8);
  CHECK(p.allocate<100, 8>() == t);
  void* big = p.allocate(40000);
  REQUIRE(big);
  fill(big, 40000, 7);
  CHECK_EQ(p.stats().large, 1u);
  p.deallocate(big, 40000);
}

TEST_CASE("family: bucket pool over a deallocating source returns its free blocks") {
  counting c;
  {
    bucket_pool<counting_ref> p(counting_ref{&c});
    void* x = p.allocate(16);
    void* y = p.allocate(1000);
    p.deallocate(x, 16);
    p.deallocate(y, 1000);
    CHECK_EQ(c.live.load(), 2);
  }
  CHECK_EQ(c.live.load(), 0);
}

// ---------------------------------------------------------------- default pool

TEST_CASE("family: default pool reuses a freed block on its own thread, at either bucket path") {
  void* x = default_pool::allocate(200);
  REQUIRE(x);
  CHECK(aligned16(x));
  default_pool::deallocate(x, 200);
  CHECK(default_pool::allocate<200>() == x);
  default_pool::deallocate<200>(x);
  CHECK(default_pool::allocate(193) == x); // 193 to 256 share a bucket at 64-byte alignment
  default_pool::deallocate(x, 256);
  const auto s = default_pool::stats();
  CHECK(s.allocations >= 3u);
  CHECK_EQ(s.remote_frees, 0u);
  void* big = default_pool::allocate(100000);
  REQUIRE(big);
  fill(big, 100000, 3);
  CHECK_EQ(default_pool::stats().large, s.large + 1);
  default_pool::deallocate(big, 100000);
  default_pool::deallocate(nullptr, 16);
}

TEST_CASE("family: a block freed on another thread goes to its owner's inbox and is reused") {
  // A bucket this test alone uses, emptied first so the next allocation must look at the
  // inbox before carving.
  constexpr std::size_t n = 30000;
  std::vector<void*> drained;
  void* p = default_pool::allocate(n);
  REQUIRE(p);
  const auto before = default_pool::stats();
  std::thread([p] { default_pool::deallocate(p, n); }).join();
  CHECK_EQ(default_pool::stats().collected, before.collected); // not yet merged
  CHECK(default_pool::allocate(n) == p);                       // the inbox was merged
  CHECK_EQ(default_pool::stats().collected, before.collected + 1);
  default_pool::deallocate(p, n);
  // collect() merges without allocating.
  void* q = default_pool::allocate(n);
  std::thread([q] { default_pool::deallocate(q, n); }).join();
  CHECK_EQ(default_pool::collect(), 1u);
  CHECK(default_pool::allocate(n) == q);
  default_pool::deallocate(q, n);
}

TEST_CASE("family: a thread's state outlives it and the next thread adopts it") {
  constexpr std::size_t n = 2900; // a bucket no other case uses
  void* left = nullptr;
  std::thread([&] { left = default_pool::allocate(n); }).join(); // exits with its block live
  REQUIRE(left);
  fill(left, n, 9);
  default_pool::deallocate(left, n); // into the abandoned state's inbox
  std::uint64_t adopted_allocations = 1;
  void* again = nullptr;
  std::thread([&] {
    adopted_allocations = default_pool::stats().allocations; // before any allocation here
    again = default_pool::allocate(n);
    default_pool::deallocate(again, n);
  }).join();
  CHECK(adopted_allocations == 0u); // no state until the first allocation...
  CHECK(again == left);             // ...which adopted the exited thread's, inbox and all
}

namespace {
struct allocates_at_exit {
  void* got = nullptr;
  bool* ok = nullptr;
  bool* after_hook = nullptr;
  ~allocates_at_exit() {
    // Where the pool's thread-exit hook was constructed later, destroyed after it.
    *after_hook = vtr::alloc::detail::tls_exited;
    void* p = default_pool::allocate(64);
    void* q = cpu_bump::allocate(64);
    *ok = p && q && got;
    default_pool::deallocate(p, 64);
    default_pool::deallocate(got, 64);
  }
};
// Function-local, so it is constructed when this runs, not with the namespace-scope
// thread-locals of the file (GCC initializes those together, the pool's hook among them).
allocates_at_exit& at_exit() {
  thread_local allocates_at_exit a;
  return a;
}
} // namespace

TEST_CASE("family: allocation in a thread-local destructor after the pool's exit hook works") {
  bool ok = false, after_hook = false;
  std::thread([&] {
    at_exit().ok = &ok; // constructed before the pool's hook
    at_exit().after_hook = &after_hook;
    at_exit().got = default_pool::allocate(64);
  }).join();
#if defined(_WIN32)
  // Windows constructs a program's namespace-scope thread-locals as the thread starts, so
  // the hook outlives every function-local one: the pool's own state serves this destructor.
  CHECK(!after_hook);
#else
  CHECK(after_hook); // the borrowed-state path ran
#endif
  CHECK(ok);
}

TEST_CASE("family: default pool under four threads trading blocks hands out no byte twice") {
  struct item {
    void* p;
    std::size_t n;
    unsigned char stamp;
  };
  std::mutex m;
  std::vector<item> exchange;
  std::atomic<bool> bad{false};
  std::vector<std::thread> threads;
  for (unsigned t = 0; t < 4; ++t)
    threads.emplace_back([&, t] {
      std::mt19937 rng(t + 100);
      std::vector<item> live;
      for (int i = 0; i < 20000; ++i) {
        const auto op = static_cast<unsigned>(rng() % 3);
        if (op == 0 || live.empty()) {
          const std::size_t n = 1 + rng() % 2048;
          void* p = default_pool::allocate(n);
          if (!p) {
            bad = true;
            return;
          }
          const auto stamp = static_cast<unsigned char>(1 + rng() % 255);
          fill(p, n, stamp);
          live.push_back({p, n, stamp});
        } else {
          const std::size_t k = rng() % live.size();
          item x = live[k];
          live[k] = live.back();
          live.pop_back();
          if (!intact(x.p, x.n, x.stamp))
            bad = true;
          if (op == 1) {
            default_pool::deallocate(x.p, x.n);
          } else { // hand it to whichever thread takes it next
            std::lock_guard g(m);
            exchange.push_back(x);
            if (exchange.size() > 16) {
              item y = exchange.front();
              exchange.erase(exchange.begin());
              live.push_back(y);
            }
          }
        }
      }
      for (auto& x : live) {
        if (!intact(x.p, x.n, x.stamp))
          bad = true;
        default_pool::deallocate(x.p, x.n);
      }
    });
  for (auto& th : threads)
    th.join();
  for (auto& x : exchange)
    default_pool::deallocate(x.p, x.n);
  CHECK(!bad);
}

TEST_CASE("family: the per-CPU bump hands out aligned, distinct memory") {
  void* a = cpu_bump::allocate(10);
  void* b = cpu_bump::allocate(10);
  REQUIRE(a && b);
  CHECK(aligned16(a) && aligned16(b) && a != b);
  cpu_bump::deallocate(a, 10); // nothing
  CHECK(cpu_bump::allocate(10) != a);
}

// ---------------------------------------------------------------- single-instance pool

// Its free does nothing, so coroutine frames from it carry the one-word "nothing to free"
// trailer and make no call when freed.
static_assert(deallocate_is_noop<single_instance_pool<>>);
static_assert(deallocate_is_noop<allocator_ref<single_instance_pool<>>>);

TEST_CASE("family: single-instance pool returns its one block again and again") {
  counting c;
  {
    single_instance_pool<counting_ref> s(counting_ref{&c});
    void* first = s.allocate(300);
    REQUIRE(first);
    s.deallocate(first, 300);
    for (int i = 0; i < 10; ++i) {
      void* p = s.allocate(300);
      CHECK(p == first);
      s.deallocate(p, 300);
    }
    CHECK(s.allocate<300>() == first); // the compile-time form, the same block
    s.deallocate<300>(first);
    CHECK_EQ(c.allocations.load(), 1);
    CHECK_EQ(c.live.load(), 1); // deallocate gave nothing back
    CHECK_EQ(s.acquisitions(), 1u);
    CHECK(s.allocate(200) == first); // smaller fits
    s.deallocate(first, 200);
    void* bigger = s.allocate(400); // replaces the block
    REQUIRE(bigger);
    CHECK_EQ(s.acquisitions(), 2u);
    CHECK_EQ(s.block_size(), 400u);
    CHECK_EQ(c.live.load(), 1); // the old block went back
    s.deallocate(bigger, 400);
    CHECK(s.allocate(300) == bigger);
    s.deallocate(bigger, 300);
  }
  CHECK_EQ(c.live.load(), 0); // the destructor returned the block
  CHECK_EQ(c.mismatches.load(), 0);
}

TEST_CASE("family: single-instance pool replaces a block not aligned enough") {
  counting c;
  {
    single_instance_pool<counting_ref> s(counting_ref{&c});
    void* p = s.allocate(24);
    s.deallocate(p, 24);
    CHECK_EQ(s.block_alignment(), 32u); // natural for 24 bytes, not more
    CHECK(aligned_to(p, 32));
    CHECK(s.allocate(20) == p); // a smaller natural request fits its alignment too
    s.deallocate(p, 20);
    CHECK(s.allocate(24, 16) == p); // so does a smaller explicit one
    s.deallocate(p, 24, 16);
    void* q = s.allocate(24, 256); // same size, more alignment: a new block
    REQUIRE(q);
    CHECK(aligned_to(q, 256));
    CHECK_EQ(s.acquisitions(), 2u);
    s.deallocate(q, 24, 256);
    CHECK(s.allocate(24) == q); // less alignment: the block serves
    s.deallocate(q, 24);
    CHECK(panics_saying("valid_alignment", [&] { (void)s.allocate(24, 24); }));
    CHECK(panics_saying("n != 0", [&] { (void)s.allocate(0); }));
  }
  {
    // A block taken for a small explicit alignment is still natural for its size, so a
    // later natural request of that size (64-aligned at 1000 bytes) reuses it correctly.
    single_instance_pool<counting_ref> s(counting_ref{&c});
    void* p = s.allocate(1000, 16);
    REQUIRE(p);
    s.deallocate(p, 1000, 16);
    CHECK_EQ(s.block_alignment(), 64u);
    void* q = s.allocate(1000);
    CHECK(q == p);
    CHECK(aligned_to(q, 64));
    s.deallocate(q, 1000);
  }
  CHECK_EQ(c.live.load(), 0);
  CHECK_EQ(c.mismatches.load(), 0); // the destructor freed each block as it was taken
}

TEST_CASE("family: single-instance pool over an arena, the default pool or a limit") {
  pool_detail::chunk_carver<pages, local> a;
  single_instance_pool<allocator_ref<decltype(a)>> over_arena(a);
  void* p = over_arena.allocate(128);
  over_arena.deallocate(p, 128);
  CHECK(over_arena.allocate(128) == p);
  over_arena.deallocate(p, 128);
  single_instance_pool<> over_pool;
  void* q = over_pool.allocate(64);
  over_pool.deallocate(q, 64);
  CHECK(over_pool.allocate(64) == q);
  over_pool.deallocate(q, 64);
  limited<> ten(10);
  single_instance_pool<allocator_ref<limited<>>> within(ten);
  CHECK(within.allocate(11) == nullptr);
  CHECK_EQ(within.acquisitions(), 0u);
  void* r = within.allocate(10); // after a refusal the pool works
  CHECK(r != nullptr);
  within.deallocate(r, 10);
}

// CA-1: a size near SIZE_MAX (an overflowed multiplication) must end the program, not round
// up to a zero-byte block.
TEST_CASE("family: a size near SIZE_MAX ends the program at every allocator") {
  constexpr std::size_t huge = SIZE_MAX - 100;
  const char* const pages_say = "out of memory: page heap, ";
  CHECK(panics_saying(pages_say, [] { (void)pages::allocate(huge); }));
  CHECK(panics_saying(pages_say, [] { (void)pages::allocate(huge, 64); }));
  CHECK(panics_saying(pages_say, [] { (void)untracked_pages::allocate(huge); }));
  CHECK(panics_saying(pages_say, [] { (void)default_pool::allocate(huge); }));
  bucket_pool<pages> bp;
  CHECK(panics_saying(pages_say, [&] { (void)bp.allocate(huge); }));
  single_instance_pool<> once;
  CHECK(panics_saying(pages_say, [&] { (void)once.allocate(huge); }));
  pool_detail::chunk_carver<pages, local> a;
  CHECK(panics_saying("out of memory: pool chunks, ", [&] { (void)a.allocate(huge); }));
  CHECK(panics_saying("out of memory: from_std, ",
                      [] { (void)from_std<std::allocator<int>>{}.allocate(huge); }));
#if !VTR_ALLOC_PAGES_FROM_NEW // a sanitizer's ::operator new ends the program itself
  const volatile std::size_t most = max_request; // taken by from_std, refused by the system
  CHECK(panics_saying("out of memory: from_std, ",
                      [&] { (void)from_std<std::allocator<int>>{}.allocate(most); }));
#endif
}

// ---------------------------------------------------------------- standard adapters

TEST_CASE("family: std_allocator serves containers, over-aligned types included") {
  std::vector<int, std_allocator<int>> v;
  for (int i = 0; i < 1000; ++i)
    v.push_back(i);
  CHECK_EQ(v[999], 999);
  struct alignas(64) wide {
    char b[64];
  };
  std::vector<wide, std_allocator<wide>> w(10);
  CHECK_EQ(reinterpret_cast<std::uintptr_t>(w.data()) % 64, 0u);
  counting c;
  {
    std::vector<int, std_allocator<int, counting_ref>> counted(
        std_allocator<int, counting_ref>(counting_ref{&c}));
    counted.resize(100);
    CHECK(c.live.load() >= 1);
  }
  CHECK_EQ(c.live.load(), 0);
  CHECK(std_allocator<int>() == std_allocator<long>());
}

TEST_CASE("family: pmr adapter serves pmr containers and any alignment") {
  memory_resource_adapter<> r;
  std::pmr::vector<int> v(&r);
  for (int i = 0; i < 1000; ++i)
    v.push_back(i);
  CHECK_EQ(v[500], 500);
  for (std::size_t align : {1u, 16u, 32u, 128u, 4096u}) {
    void* p = r.allocate(100, align);
    CHECK_EQ(reinterpret_cast<std::uintptr_t>(p) % align, 0u);
    fill(p, 100, 5);
    r.deallocate(p, 100, align);
  }
  CHECK(r.is_equal(r));
  memory_resource_adapter<> other;
  CHECK(!r.is_equal(other));
}

namespace {
// A standard Allocator that is not std::allocator (from_std's generic path).
template <class T>
struct plain_allocator {
  using value_type = T;
  plain_allocator() = default;
  template <class U>
  plain_allocator(const plain_allocator<U>&) noexcept {} // NOLINT(google-explicit-constructor)
  T* allocate(std::size_t n) { return std::allocator<T>{}.allocate(n); }
  void deallocate(T* p, std::size_t n) noexcept { std::allocator<T>{}.deallocate(p, n); }
  friend bool operator==(plain_allocator, plain_allocator) noexcept { return true; }
};
} // namespace

TEST_CASE("family: standard and pmr allocators as allocators of the family") {
  from_std<std::allocator<int>> s;
  void* p = s.allocate(33);
  REQUIRE(p);
  CHECK(aligned16(p));
  s.deallocate(p, 33);
  std::pmr::monotonic_buffer_resource mono;
  from_pmr m(&mono);
  void* q = m.allocate(100);
  CHECK(q && aligned16(q));
  m.deallocate(q, 100);
  pool_detail::chunk_carver<from_pmr, local> a(from_pmr{std::pmr::new_delete_resource()});
  CHECK(a.allocate(10) != nullptr);
  for (std::size_t align : {32u, 64u, 256u, 8192u}) {
    void* w = s.allocate(100, align); // std::allocator: asked for the alignment
    REQUIRE(w);
    CHECK(aligned_to(w, align));
    fill(w, 100, 9);
    s.deallocate(w, 100, align);
  }
  from_std<plain_allocator<int>> g; // any other: over-allocated, the original pointer kept
  for (std::size_t align : {std::size_t{natural}, std::size_t{32}, std::size_t{64},
                            std::size_t{256}, std::size_t{8192}}) {
    void* w = g.allocate(100, align);
    REQUIRE(w);
    CHECK(aligned_to(w, align == natural ? 64 : align));
    fill(w, 100, 9);
    g.deallocate(w, 100, align);
  }
}

TEST_CASE("family: a pmr resource or standard allocator that throws ends the program") {
  alignas(16) std::byte room[64];
  std::pmr::monotonic_buffer_resource small(room, sizeof room, std::pmr::null_memory_resource());
  from_pmr m(&small);
  CHECK(panics_saying("out of memory: from_pmr, 4096 bytes", [&] { (void)m.allocate(4096); }));
  from_std<std::pmr::polymorphic_allocator<int>> s{std::pmr::polymorphic_allocator<int>(&small)};
  CHECK(panics_saying("out of memory: from_std, 4096 bytes", // as it comes
                      [&] { (void)s.allocate(4096, 16); }));
  CHECK(panics_saying("out of memory: from_std, 4352 bytes", // with room to align it
                      [&] { (void)s.allocate(4096, 256); }));
  CHECK(s.allocate(16, 16) == room);
}

namespace {
struct throws_a_number final : std::pmr::memory_resource {
  void* do_allocate(std::size_t, std::size_t) override { throw 7; }
  void do_deallocate(void*, std::size_t, std::size_t) noexcept override {}
  [[nodiscard]] bool do_is_equal(const memory_resource& other) const noexcept override {
    return this == &other;
  }
};
} // namespace

TEST_CASE("family: whatever a resource or allocator throws is no memory") {
  throws_a_number odd;
  CHECK(panics_saying("out of memory: from_pmr, 16 bytes",
                      [&] { (void)from_pmr(&odd).allocate(16); }));
  from_std<std::pmr::polymorphic_allocator<int>> s{std::pmr::polymorphic_allocator<int>(&odd)};
  CHECK(panics_saying("out of memory: from_std, 16 bytes", [&] { (void)s.allocate(16); }));
}

// CA-9: from_std<std::allocator> asks for the size and alignment, nothing over: a 100-byte
// natural (64-aligned) block held 176 bytes when it was over-allocated by the alignment.
TEST_CASE("family: from_std over std::allocator does not over-allocate") {
  from_std<std::allocator<int>> s;
  for (std::size_t n : {17u, 100u, 1000u}) {
    void* p = s.allocate(n);
    REQUIRE(p);
    CHECK(aligned_to(p, natural_alignment(n)));
#if defined(__GLIBC__) // elsewhere the system does not say how large a block it gave
    CHECK(malloc_usable_size(p) < n + 48);
#endif
    s.deallocate(p, n);
  }
}

// ---------------------------------------------------------------- alignment

namespace {
// Allocates every size in `sizes` at every alignment, checks each block's alignment and
// that no two overlap, then frees them all with the same size and alignment.
template <class A>
bool aligned_sweep(A& a, std::initializer_list<std::size_t> sizes,
                   std::initializer_list<std::size_t> aligns) {
  struct block {
    void* p;
    std::size_t n, align;
    unsigned char stamp;
  };
  std::vector<block> blocks;
  bool ok = true;
  unsigned char stamp = 1;
  for (std::size_t n : sizes)
    for (std::size_t al : aligns) {
      void* p = a.allocate(n, al);
      if (!p || !aligned_to(p, resolve_alignment(n, al)))
        ok = false;
      if (p) {
        fill(p, n, stamp);
        blocks.push_back({p, n, al, stamp++});
      }
    }
  for (auto& b : blocks)
    ok &= intact(b.p, b.n, b.stamp);
  for (auto& b : blocks)
    a.deallocate(b.p, b.n, b.align);
  return ok;
}
constexpr std::initializer_list<std::size_t> sweep_sizes = {
    1, 8, 16, 17, 24, 33, 48, 63, 64, 65, 100, 130, 200, 257, 700, 1500, 4000, 9000, 40000};
constexpr std::initializer_list<std::size_t> sweep_aligns = {natural, 1,   8,    16,   32,
                                                             64,      128, 4096, 65536};
} // namespace

TEST_CASE("family: every allocator aligns to what is asked, and naturally by default") {
  CHECK(aligned_sweep(*std::make_unique<default_pool>(), sweep_sizes, sweep_aligns));
  counting c;
  {
    pool_detail::chunk_carver<counting_ref, local> local_arena(counting_ref{&c},
                                                               {.chunk_bytes = 16384});
    pool_detail::chunk_carver<counting_ref> shared_arena(counting_ref{&c}, {.chunk_bytes = 16384});
    bucket_pool<counting_ref> pool(counting_ref{&c});
    single_instance_pool<counting_ref> single(counting_ref{&c});
    CHECK(aligned_sweep(local_arena, sweep_sizes, sweep_aligns));
    CHECK(aligned_sweep(shared_arena, sweep_sizes, sweep_aligns));
    CHECK(aligned_sweep(pool, sweep_sizes, sweep_aligns));
    // One live block at a time: each request on its own.
    bool single_ok = true;
    for (std::size_t n : sweep_sizes)
      for (std::size_t al : sweep_aligns) {
        void* p = single.allocate(n, al);
        single_ok &= p && aligned_to(p, resolve_alignment(n, al));
        if (p) {
          fill(p, n, 7);
          single_ok &= intact(p, n, 7);
        }
        single.deallocate(p, n, al);
      }
    CHECK(single_ok);
    pages pg;
    CHECK(aligned_sweep(pg, sweep_sizes, sweep_aligns));
    cpu_bump ca;
    CHECK(aligned_sweep(ca, sweep_sizes, sweep_aligns));
    region r(8 << 20);
    page_heap<> h(r.span());
    CHECK(aligned_sweep(h, sweep_sizes, sweep_aligns));
  }
  CHECK_EQ(c.live.load(), 0);
  CHECK_EQ(c.mismatches.load(), 0);
  // An alignment that is not a power of two ends the program rather than being rounded.
  CHECK(panics_saying("valid_alignment", [] { (void)default_pool::allocate(16, 24); }));
  // The natural alignment: a block under 64 bytes never crosses a cache line.
  for (std::size_t n = 1; n <= 64; ++n) {
    void* p = default_pool::allocate(n);
    const auto a = reinterpret_cast<std::uintptr_t>(p);
    CHECK_EQ(a / 64, (a + n - 1) / 64);
    default_pool::deallocate(p, n);
  }
}

TEST_CASE("family: constant size and alignment pick what the run-time call picks") {
  // Freed by the other form and taken again: the same bucket both ways.
  void* p = default_pool::allocate<100, 64>();
  REQUIRE(p);
  CHECK(aligned_to(p, 64));
  default_pool::deallocate(p, 100, 64);
  CHECK(default_pool::allocate(100, 64) == p);
  default_pool::deallocate<100, 64>(p);
  CHECK(vtr::alloc::allocate<100, 64>(*std::make_unique<default_pool>()) == p);
  default_pool::deallocate(p, 100, 64);
  // Large, aligned beyond 64 at compile time: pages.
  void* q = default_pool::allocate<64, 8192>();
  REQUIRE(q);
  CHECK(aligned_to(q, 8192));
  default_pool::deallocate<64, 8192>(q);
  pool_detail::chunk_carver<pages, local> a;
  void* r = a.allocate<24, 128>();
  CHECK(aligned_to(r, 128));
  // An allocator without the template form is called with the constants.
  counting c;
  counting_ref ref{&c};
  void* s = vtr::alloc::allocate<40, 32>(ref);
  CHECK(aligned_to(s, 32));
  vtr::alloc::deallocate<40, 32>(ref, s);
  CHECK_EQ(c.mismatches.load(), 0);
  CHECK_EQ(c.live.load(), 0);
}

TEST_CASE("family: create and destroy build objects with their type's size and alignment") {
  struct alignas(128) line_pair {
    int a, b;
    line_pair(int x, int y) : a(x), b(y) {}
  };
  struct small {
    char c[24];
  };
  default_pool dp;
  auto* lp = create<line_pair>(dp, 3, 4);
  REQUIRE(lp);
  CHECK(aligned_to(lp, 128));
  CHECK_EQ(lp->a + lp->b, 7);
  destroy(dp, lp);
  counting c;
  counting_ref ref{&c};
  auto* s = create<small>(ref);
  REQUIRE(s);
  destroy(ref, s);
  CHECK_EQ(c.mismatches.load(), 0); // freed with sizeof and alignof, as allocated
  bucket_pool<counting_ref> pool(counting_ref{&c});
  auto* t = create<small>(pool); // alignof 1: the 32-byte bucket, at 16-byte alignment
  REQUIRE(t);
  destroy(pool, t);
  auto* u = create<small>(pool);
  CHECK(u == t);
  destroy(pool, u);
}
