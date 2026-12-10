// The allocator family (decision 0040): size classes, page heap, arenas, the bucketed pools
// and the per-CPU default pool with its remote-free inbox, the single-instance pool and the
// standard adapters. The threaded cases run under TSan and ASan in their presets.
#include <vtr/allocators/arena.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/allocators/single_instance.hpp>
#include <vtr/allocators/std_adapter.hpp>
#include <vtr/testing/testing.hpp>

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <memory_resource>
#include <mutex>
#include <random>
#include <set>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace vtr::alloc;

namespace {

// Counts what it hands out and gets back; aligned allocation for arenas with aligned
// chunks.
struct counting {
  std::atomic<long> live{0};
  std::atomic<long> allocations{0};
  std::atomic<std::size_t> bytes{0};
  bool fail = false;
  void* allocate(std::size_t n) noexcept { return allocate(n, alignment); }
  void* allocate(std::size_t n, std::size_t align) noexcept {
    if (fail)
      return nullptr;
    ++live;
    ++allocations;
    bytes += n;
    // free() needs no alignment back, so chunks of any alignment share deallocate.
    return std::aligned_alloc(align, (n + align - 1) / align * align);
  }
  void deallocate(void* p, std::size_t n) noexcept {
    --live;
    bytes -= n;
    std::free(p);
  }
};

// A source whose objects are references to a `counting`.
struct counting_ref {
  counting* c;
  void* allocate(std::size_t n) noexcept { return c->allocate(n); }
  void* allocate(std::size_t n, std::size_t a) noexcept { return c->allocate(n, a); }
  void deallocate(void* p, std::size_t n) noexcept { c->deallocate(p, n); }
  bool operator==(const counting_ref&) const = default; // std_allocator compares them
};

bool aligned16(const void* p) { return reinterpret_cast<std::uintptr_t>(p) % 16 == 0; }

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

struct region {
  explicit region(std::size_t n) : bytes(n), mem(static_cast<std::byte*>(::operator new(n))) {}
  ~region() { ::operator delete(mem); }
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
  void* a = h.allocate(1);
  void* b = h.allocate(3 * page_bytes); // order 2: four pages
  void* c = h.allocate(page_bytes);
  REQUIRE(a && b && c);
  CHECK_EQ(reinterpret_cast<std::uintptr_t>(a) % page_bytes, 0u);
  CHECK_EQ(static_cast<std::byte*>(c) - static_cast<std::byte*>(b),
           static_cast<std::ptrdiff_t>(4 * page_bytes));
  CHECK_EQ(h.fresh_pages(), 6u);
  fill(b, 4 * page_bytes, 0xb0);
  h.deallocate(b, 3 * page_bytes);
  CHECK(h.allocate(2 * page_bytes + 1) == b); // the same order: the freed run
  CHECK(h.allocate(page_bytes) != a);         // order 0 has nothing free: fresh
  h.deallocate(a, page_bytes);
  h.deallocate(c, page_bytes);
  CHECK(h.allocate(1) == c); // last in, first out
  CHECK(h.allocate(1) == a);
  CHECK_EQ(h.fresh_pages(), 7u);
}

TEST_CASE("family: page heap untracked pages are aligned, and exhaustion fails cleanly") {
  region r(1 << 20);
  page_heap<local> h(r.span());
  const std::size_t cap = h.capacity_pages();
  void* p = h.allocate_untracked(10, 64 * 1024);
  REQUIRE(p);
  CHECK_EQ(reinterpret_cast<std::uintptr_t>(p) % (64 * 1024), 0u);
  CHECK(h.allocate_untracked(10, 3) == nullptr); // not a power of two
  CHECK(h.allocate_untracked(cap * page_bytes) == nullptr);
  while (h.allocate(page_bytes)) {
  }
  CHECK(h.fresh_pages() <= cap);
  CHECK(h.allocate(1) == nullptr);
  CHECK(h.allocate(std::size_t{1} << 62) == nullptr); // past the largest order
  page_heap<> empty;
  CHECK(empty.allocate(1) == nullptr);
  std::byte tiny[100];
  page_heap<> too_small(tiny);
  CHECK_EQ(too_small.capacity_pages(), 0u);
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

// ---------------------------------------------------------------- arena

TEST_CASE("family: arena bumps within chunks, gives large requests their own, frees all") {
  counting c;
  {
    arena<counting_ref, local> a(counting_ref{&c}, {.chunk_bytes = 4096});
    void* x = a.allocate(1);
    void* y = a.allocate(17);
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
}

TEST_CASE("family: arena reports out of memory from its source") {
  counting c;
  arena<counting_ref, local> a(counting_ref{&c}, {.chunk_bytes = 4096});
  c.fail = true;
  CHECK(a.allocate(16) == nullptr);
  CHECK(a.allocate(100000) == nullptr);
  CHECK(a.allocate(SIZE_MAX) == nullptr);
  c.fail = false;
  CHECK(a.allocate(16) != nullptr);
}

TEST_CASE("family: arena chunks aligned to their size name their owner") {
  counting c;
  int owner_tag = 0;
  arena<counting_ref, local> a(counting_ref{&c},
                               {.chunk_bytes = 8192, .aligned_chunks = true, .owner = &owner_tag});
  for (int i = 0; i < 300; ++i) {
    void* p = a.allocate(1 + static_cast<std::size_t>(i) % 500);
    REQUIRE(p);
    CHECK(decltype(a)::chunk_owner(p, 8192) == &owner_tag);
  }
}

TEST_CASE("family: concurrent arena under four threads hands out no byte twice") {
  counting c;
  {
    arena<counting_ref> a(counting_ref{&c}, {.chunk_bytes = 16384});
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
  arena<counting_ref, local> a(counting_ref{&c});
  bucket_pool<allocator_ref<decltype(a)>> p(a);
  void* x = p.allocate(100); // the 112-byte bucket
  void* y = p.allocate<112>();
  REQUIRE(x && y);
  p.deallocate(x, 100);
  CHECK(p.allocate<100>() == x); // the same bucket, at compile time
  p.deallocate<112>(y);
  CHECK(p.allocate(97) == y);
  CHECK(p.allocate(200) != y); // another bucket: carved
  CHECK_EQ(p.stats().carved, 3u);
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
  CHECK(default_pool::allocate(193) == x); // 193 to 224 share a bucket
  default_pool::deallocate(x, 224);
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
  CHECK(default_pool::allocate(n) == p);                     // the inbox was merged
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
    // Destroyed after the pool's thread-exit hook, which was constructed later.
    *after_hook = vtr::alloc::detail::tls_exited;
    void* p = default_pool::allocate(64);
    void* q = cpu_arena::allocate(64);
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
  CHECK(after_hook); // the borrowed-state path ran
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

TEST_CASE("family: the per-CPU arena hands out aligned, distinct memory") {
  void* a = cpu_arena::allocate(10);
  void* b = cpu_arena::allocate(10);
  REQUIRE(a && b);
  CHECK(aligned16(a) && aligned16(b) && a != b);
  cpu_arena::deallocate(a, 10); // nothing
  CHECK(cpu_arena::allocate(10) != a);
}

// ---------------------------------------------------------------- single-instance pool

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
    CHECK_EQ(c.allocations.load(), 1);
    CHECK_EQ(s.allocations(), 11u);
    CHECK(s.allocate(200) == first); // smaller fits
    s.deallocate(first, 200);
    void* bigger = s.allocate(400); // replaces the block
    REQUIRE(bigger);
    CHECK_EQ(s.acquisitions(), 2u);
    CHECK_EQ(c.live.load(), 1); // the old block went back
    // In use: the source serves a second live allocation, and takes it back.
    void* second = s.allocate(400);
    REQUIRE(second);
    CHECK(second != bigger);
    CHECK_EQ(s.fallbacks(), 1u);
    CHECK_EQ(c.live.load(), 2);
    s.deallocate(second, 400);
    CHECK_EQ(c.live.load(), 1);
    s.deallocate(bigger, 400);
    CHECK(!s.in_use());
  }
  CHECK_EQ(c.live.load(), 0); // the destructor returned the block
}

TEST_CASE("family: single-instance pool over an arena, the default pool or a failing source") {
  arena<pages, local> a;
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
  counting c;
  c.fail = true;
  single_instance_pool<counting_ref> failing(counting_ref{&c});
  CHECK(failing.allocate(10) == nullptr);
  CHECK(!failing.in_use());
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
  arena<from_pmr, local> a(from_pmr{std::pmr::new_delete_resource()});
  CHECK(a.allocate(10) != nullptr);
}
