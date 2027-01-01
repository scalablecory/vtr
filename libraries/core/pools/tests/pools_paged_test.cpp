// paged_buffer_pool: growth by slabs, give-back with one spare, large buffers as slabs of
// their own, an allocator with a limit and one without memory, and the panics of a bad
// release; over the hosted pages, over a span provider and over a counting allocator that
// can refuse.
#include <cstdint>
#include <cstring>
#include <memory>
#include <set>
#include <thread>
#include <utility>
#include <vector>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/allocators/provider.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace {

// What the counting allocator saw: runs live, every take and give, and the refusals it is
// told to make.
struct ledger {
  std::size_t live = 0;       // runs taken and not given back
  std::size_t live_bytes = 0; // their bytes, as requested
  std::size_t takes = 0;
  std::size_t gives = 0;
  std::size_t refused = 0;
  bool refuse = false;            // refuse every take while set
  std::vector<std::size_t> sizes; // each take's size, in order
  std::vector<void*> runs;        // each take's address, in order
};

// An allocator over the hosted pages that records into a ledger and refuses on request, as
// one at its limit does.
struct counting {
  static constexpr bool can_refuse = true;
  ledger* book;
  void* allocate(std::size_t bytes, std::size_t align) noexcept {
    if (book->refuse) {
      ++book->refused;
      return nullptr;
    }
    void* p = vtr::alloc::pages::allocate(bytes, align);
    ++book->live;
    ++book->takes;
    book->live_bytes += bytes;
    book->sizes.push_back(bytes);
    book->runs.push_back(p);
    return p;
  }
  void deallocate(void* p, std::size_t bytes, std::size_t align) noexcept {
    --book->live;
    ++book->gives;
    book->live_bytes -= bytes;
    vtr::alloc::pages::deallocate(p, bytes, align);
  }
};
static_assert(vtr::alloc::allocator<counting>);

// An allocator over a span_provider (a test's region, as a no-OS platform's provider is).
struct over_provider {
  vtr::alloc::span_provider* provider;
  void* allocate(std::size_t bytes, std::size_t align) noexcept {
    auto got = provider->allocate(bytes, align);
    if (!got)
      vtr::out_of_memory("the region", bytes);
    return got->data();
  }
  void deallocate(void* p, std::size_t bytes, std::size_t align) noexcept {
    provider->deallocate({static_cast<std::byte*>(p), bytes}, align);
  }
};
static_assert(vtr::alloc::allocator<over_provider>);

using counted_pool = vtr::paged_buffer_pool<counting>;

// Ends a panics() child right after the step that should have panicked, so a later failure
// (the pool's destructor seeing a lease out) cannot stand in for it.
[[noreturn]] void survived() { vtr::testing::exit_child(0); }

// Takes `n` leases from `pool`, each REQUIRE'd.
template <class Pool>
std::vector<vtr::lease> take(Pool& pool, std::size_t n) {
  std::vector<vtr::lease> out;
  for (std::size_t i = 0; i < n; ++i) {
    out.push_back(pool.try_acquire());
    REQUIRE(out.back());
  }
  return out;
}

// A pool with static storage is constant-initialized: no initializer code runs for it.
constinit vtr::paged_buffer_pool<> constant_pool(2048);

} // namespace

TEST_CASE("paged pools: a pool with static storage is constant-initialized and grows") {
  CHECK_EQ(constant_pool.count(), 0u);
  auto a = constant_pool.try_acquire();
  REQUIRE(a);
  CHECK_EQ(constant_pool.slabs().slabs, 1u);
  a.reset();
}

TEST_CASE("paged pools: a new pool holds nothing until the first acquire") {
  ledger book;
  counted_pool pool(2048, counting{&book});
  CHECK_EQ(book.takes, 0u);
  CHECK_EQ(pool.count(), 0u);
  CHECK_EQ(pool.stats().reserved_bytes, 0u);
  auto a = pool.try_acquire();
  REQUIRE(a);
  // The slab's run alone: its record comes from the default pool.
  REQUIRE(book.sizes.size() == 1u);
  CHECK_EQ(book.sizes[0], std::size_t{2048} * pool.buffers_per_slab());
  CHECK_EQ(pool.count(), pool.buffers_per_slab());
  CHECK_EQ(a.capacity(), 2048u);
}

TEST_CASE("paged pools: a slab is the smallest page run that holds four buffers, a page at least") {
  // {buffer size, buffers in a slab}: 100 rounds to a stride of 128, a page of 32; 320 does
  // not divide a page (12 of them); 1000 rounds to 1024, four to a page; 1025 to 1088, whose
  // four take 8 KiB (7 of them); 3072's four take 16 KiB (5).
  constexpr std::uint32_t cases[][2] = {{64, 64},  {100, 32}, {320, 12}, {1000, 4}, {1025, 7},
                                        {2048, 4}, {3072, 5}, {4096, 4}, {8192, 4}, {8193, 1}};
  for (const auto& [size, count] : cases) {
    CHECK_EQ(counted_pool::slab_count(size), count);
    const std::size_t stride = (size + 63) / 64 * 64;
    ledger book;
    counted_pool pool(size, counting{&book});
    const std::uint32_t n = pool.buffers_per_slab();
    CHECK_EQ(n, count);
    auto held = take(pool, n);
    REQUIRE(book.sizes.size() == 1u); // the slab: its buffers and nothing else
    CHECK_EQ(book.sizes[0], stride * n);
    std::byte* lowest = held[0].storage();
    std::byte* highest = held[0].storage();
    for (auto& lent : held) {
      CHECK_EQ(reinterpret_cast<std::uintptr_t>(lent.storage()) % 64, 0u);
      lowest = lent.storage() < lowest ? lent.storage() : lowest;
      highest = lent.storage() > highest ? lent.storage() : highest;
    }
    CHECK(static_cast<void*>(lowest) == book.runs[0]);
    CHECK_EQ(static_cast<std::size_t>(highest - lowest), stride * (n - 1));
  }
}

TEST_CASE("paged pools: buffers up to large_stride share a slab; larger ones are alone") {
  ledger book;
  counted_pool shared(counted_pool::large_stride, counting{&book});
  counted_pool alone(counted_pool::large_stride + 1, counting{&book});
  CHECK_EQ(shared.buffers_per_slab(), counted_pool::slab_buffers);
  CHECK_EQ(alone.buffers_per_slab(), 1u);
  auto s = shared.try_acquire();
  auto a = alone.try_acquire();
  REQUIRE(s && a);
  // Each pool's run: slab_buffers of the shared size, exactly the stride for the large one.
  REQUIRE(book.sizes.size() == 2u);
  CHECK_EQ(book.sizes[0], counted_pool::large_stride * counted_pool::slab_buffers);
  CHECK_EQ(book.sizes[1], counted_pool::large_stride + 64);
}

TEST_CASE("paged pools: a small pool used and emptied holds one slab of a page or a few") {
  // The UEFI web host's small pools: the NTP service's 128-byte buffers (8 used at most),
  // DHCPv6's 2 KiB (4) and the mDNS responder's 2 KiB (16). Each is used to its peak and
  // emptied; what it keeps is its current slab: a page for 128 bytes, 8 KiB for 2 KiB.
  constexpr std::uint32_t cases[][3] = {{128, 8, 4096}, {2048, 4, 8192}, {2048, 16, 8192}};
  for (const auto& [size, peak, kept] : cases) {
    ledger book;
    counted_pool pool(size, counting{&book});
    take(pool, peak); // taken and released
    CHECK_EQ(book.live_bytes, std::size_t{kept});
    CHECK_EQ(pool.slabs().slabs, 1u);
  }
}

TEST_CASE("paged pools: the records of a pool's slabs do not overlap their state bytes") {
  // Three slabs of the smallest stride, whose records hold the most state bytes, each slab
  // filled and emptied in turn: a record overlapping the next one's state bytes would
  // corrupt a header or a state byte, and a release would panic or crash.
  ledger book;
  {
    counted_pool pool(64, counting{&book});
    const std::uint32_t n = pool.buffers_per_slab();
    auto first = take(pool, n);
    auto second = take(pool, n);
    auto third = take(pool, n);
    CHECK_EQ(pool.slabs().slabs, 3u);
    CHECK_EQ(book.live, 3u); // three slabs; their records from the default pool
    for (auto* group : {&second, &first, &third}) {
      for (auto& lent : *group)
        std::memset(lent.storage(), 0x5a, 64);
      group->clear();
    }
    CHECK_EQ(pool.stats().live_bytes, 0u);
    CHECK_EQ(pool.available(), n);
  }
  CHECK_EQ(book.live, 0u);
}

TEST_CASE("paged pools: can_lend() is false only when a fixed pool has lent every buffer") {
  vtr::fixed_buffer_pool<64, 1> one;
  CHECK(one.can_lend());
  vtr::lease lent = one.try_acquire();
  CHECK(!one.can_lend());
  lent.reset();
  CHECK(one.can_lend());

  vtr::paged_buffer_pool<> growing(64);
  CHECK(growing.can_lend()); // before its first slab
  const auto slab = take(growing, growing.buffers_per_slab());
  CHECK_EQ(growing.available(), 0u);
  CHECK(growing.can_lend());
}

TEST_CASE("paged pools: the pool grows past its first slab and gives the slab back") {
  ledger book;
  {
    counted_pool pool(2048, counting{&book});
    const std::uint32_t n = pool.buffers_per_slab();
    auto first = take(pool, n);
    CHECK_EQ(book.takes, 1u);    // the slab
    auto second = take(pool, 1); // the first slab is full: a second is taken
    CHECK_EQ(book.takes, 2u);
    CHECK_EQ(pool.count(), 2 * n);
    CHECK_EQ(pool.slabs().slabs, 2u);
    CHECK_EQ(pool.stats().reserved_bytes, std::size_t{2048} * 2 * n);
    second.clear(); // the current slab is wholly free again
    CHECK_EQ(book.gives, 0u);
    first.clear(); // the first slab empties; the second's free buffers fill a slab
    CHECK_EQ(book.gives, 1u);
    CHECK_EQ(book.live, 1u); // the second slab
    CHECK_EQ(pool.count(), n);
    CHECK_EQ(pool.slabs().given_back, 1u);
    CHECK_EQ(pool.stats().live_bytes, 0u);
    CHECK_EQ(pool.stats().cached_bytes, std::size_t{2048} * n);
  }
  CHECK_EQ(book.live, 0u); // the destructor gave the rest back
}

TEST_CASE("paged pools: an emptied slab is kept as the one spare when the others are short") {
  ledger book;
  counted_pool pool(2048, counting{&book});
  const std::uint32_t n = pool.buffers_per_slab();
  auto first = take(pool, n);
  auto second = take(pool, n); // two full slabs; the second is current
  CHECK_EQ(book.takes, 2u);
  first.clear(); // the second slab has no free buffer: the first stays, as the spare
  CHECK_EQ(book.gives, 0u);
  CHECK_EQ(pool.count(), 2 * n);
  second.pop_back(); // a release into the current slab: still short of a slab's worth
  CHECK_EQ(book.gives, 0u);
  second.clear(); // the current slab empties too: now the spare goes
  CHECK_EQ(book.gives, 1u);
  CHECK_EQ(pool.count(), n);
  CHECK_EQ(pool.available(), n);
}

TEST_CASE("paged pools: a spare that becomes current again is not given back as the spare") {
  ledger book;
  counted_pool pool(2048, counting{&book});
  const std::uint32_t n = pool.buffers_per_slab();
  auto first = take(pool, n);
  auto second = take(pool, n);
  auto third = take(pool, n); // three full slabs; the third current
  second[0].reset();          // the second slab is partial
  first.clear();              // the first is wholly free, but for its last buffer, the guest
  second[1].reset();          // the guest goes home: the first is kept, the others are short
  CHECK_EQ(book.gives, 0u);
  auto again = take(pool, 2); // the new guest; then the first, the newest partial, serves
  again.clear();              // one to the second slab, one back into the current one, the first
  third.resize(1);            // the third slab: all free but one
  // The other free buffers fill a slab now; the first is current, so nothing goes back.
  auto once = take(pool, 1);
  once.clear();
  CHECK_EQ(book.gives, 0u);
  CHECK_EQ(pool.slabs().slabs, 3u);
  CHECK_EQ(pool.count(), 3 * n);
  CHECK(pool.owns(take(pool, 1)[0].storage()));
}

TEST_CASE("paged pools: a buffer that comes back to a full pool is the next one out") {
  ledger book;
  counted_pool pool(2048, counting{&book});
  const std::uint32_t n = pool.buffers_per_slab();
  auto first = take(pool, n);
  auto second = take(pool, n); // two full slabs; the second is current
  const std::byte* one = first[0].storage();
  const std::byte* two = first[1].storage();
  first[0].reset();
  first[0] = pool.try_acquire();
  CHECK_EQ(first[0].storage(), one);
  first[0].reset();
  first[1].reset(); // the later one takes its place, and the first goes home
  first[1] = pool.try_acquire();
  CHECK_EQ(first[1].storage(), two);
  first[0] = pool.try_acquire();
  CHECK_EQ(first[0].storage(), one);
  CHECK_EQ(book.takes, 2u);
}

TEST_CASE("paged pools: a buffer that comes and goes leaves the current slab current") {
  vtr::paged_buffer_pool<> pool(2048);
  auto first = take(pool, pool.buffers_per_slab());
  auto second = take(pool, pool.buffers_per_slab()); // the current slab
  first[0].reset();
  first[0] = pool.try_acquire();
  const std::byte* of_current = second[0].storage();
  second[0].reset();
  first[1].reset(); // to its own slab, behind the current one's
  second[0] = pool.try_acquire();
  CHECK_EQ(second[0].storage(), of_current);
}

TEST_CASE("paged pools: after a refused growth the last buffer goes home to its slab") {
  ledger book;
  {
    counted_pool pool(16384, counting{&book}); // a slab for each buffer
    auto out = take(pool, 2);
    book.refuse = true;
    CHECK(!pool.try_acquire()); // no slab is current from here on
    out.clear();
    CHECK_EQ(pool.in_use(), 0u);
  }
  CHECK_EQ(book.takes, 2u);
  CHECK_EQ(book.live, 0u);
}

// Buffers come and go in random order, and the pool is emptied again and again. Beside it a
// plain set of what is out.
TEST_CASE("paged pools: in any order no buffer is out twice and an idle pool holds two slabs") {
  for (const std::uint32_t size : {128u, 2048u, 16384u}) // 32 in a slab, 4, and 1
    for (std::uint32_t seed = 1; seed <= 20; ++seed) {
      ledger book;
      {
        counted_pool pool(size, counting{&book});
        std::vector<vtr::lease> out;
        std::set<const std::byte*> places;
        std::uint32_t x = seed;
        const auto draw = [&](std::size_t below) {
          x = x * 1664525u + 1013904223u;
          return (x >> 8) % below;
        };
        for (int round = 0; round < 6; ++round) {
          const std::size_t most = 1 + draw(3 * pool.buffers_per_slab() + 3);
          for (int step = 0; step < 300; ++step) {
            if (out.empty() || (out.size() < most && draw(2) == 0)) {
              out.push_back(pool.try_acquire());
              REQUIRE(out.back());
              CHECK(places.insert(out.back().storage()).second); // it was not out
              CHECK(pool.owns(out.back().storage()));
            } else {
              std::swap(out[draw(out.size())], out.back());
              places.erase(out.back().storage());
              out.pop_back();
            }
            CHECK_EQ(pool.in_use(), out.size());
            CHECK_EQ(pool.available() + pool.in_use(), pool.count());
            CHECK_EQ(book.live, pool.slabs().slabs);
          }
          while (!out.empty()) {
            std::swap(out[draw(out.size())], out.back());
            out.pop_back();
          }
          places.clear();
          CHECK(pool.slabs().slabs <= 2);
        }
      }
      CHECK_EQ(book.live, 0u);
    }
}

TEST_CASE("paged pools: an acquire takes a slab with free buffers before a new one") {
  ledger book;
  counted_pool pool(2048, counting{&book});
  const std::uint32_t n = pool.buffers_per_slab();
  auto first = take(pool, n);
  auto second = take(pool, n);
  std::byte* back = first[3].storage();
  first[3].reset();           // the first slab has one free buffer again,
  first[2].reset();           // now that this one is the guest
  auto third = take(pool, 2); // the guest; then the second slab is full, and the first serves
  CHECK(third[1].storage() == back);
  CHECK_EQ(book.takes, 2u);    // two slabs
  auto fourth = take(pool, 1); // both full now
  CHECK_EQ(book.takes, 3u);
}

TEST_CASE("paged pools: without memory for a slab the program ends") {
  std::vector<std::byte> region(std::size_t{3} * 8192); // one slab and some, wherever it lies
  vtr::alloc::span_provider provider(region);
  vtr::paged_buffer_pool<over_provider> pool(2048, over_provider{&provider});
  const auto first = take(pool, pool.buffers_per_slab());
  CHECK(vtr::testing::panics_saying("out of memory: the region, 8192 bytes", [&] {
    std::vector<vtr::lease> more;
    for (int i = 0; i < 12; ++i)
      more.push_back(pool.try_acquire());
    survived();
  }));
}

TEST_CASE("paged pools: a limit's refusal is an empty lease, counted, then recovery") {
  ledger book;
  counted_pool pool(2048, counting{&book});
  const std::uint32_t n = pool.buffers_per_slab();
  auto held = take(pool, n);
  book.refuse = true;
  auto refused = pool.try_acquire();
  CHECK(!refused);
  CHECK_EQ(pool.stats().acquire_failures, 1u);
  CHECK_EQ(pool.slabs().refusals, 1u);
  CHECK_EQ(book.refused, 1u);
  CHECK_EQ(pool.count(), n);
  held.pop_back(); // a released buffer serves without the allocator
  auto again = pool.try_acquire();
  CHECK(again);
  CHECK_EQ(pool.stats().acquire_failures, 1u);
  book.refuse = false;
  auto grown = pool.try_acquire();
  CHECK(grown);
  CHECK_EQ(book.takes, 2u); // two slabs
}

TEST_CASE("paged pools: a refused large run is an empty lease and leaks nothing") {
  ledger book;
  constexpr std::uint32_t size = 16 * 1024;
  {
    counted_pool pool(size, counting{&book});
    book.refuse = true;
    const auto before = vtr::alloc::default_pool::stats();
    CHECK(!pool.try_acquire());
    const auto after = vtr::alloc::default_pool::stats();
    CHECK_EQ(after.allocations - after.frees, before.allocations - before.frees); // no record
    CHECK_EQ(pool.slabs().refusals, 1u);
    book.refuse = false;
    auto a = pool.try_acquire();
    REQUIRE(a);
    CHECK_EQ(book.live, 1u);
  }
  CHECK_EQ(book.live, 0u);
}

TEST_CASE("paged pools: large buffers cost their stride and go back with one spare") {
  ledger book;
  constexpr std::uint32_t size = 128 * 1024;
  counted_pool pool(size, counting{&book});
  auto held = take(pool, 4);
  CHECK_EQ(pool.slabs().slabs, 4u);
  CHECK_EQ(book.live, 4u); // four runs
  CHECK_EQ(book.live_bytes, std::size_t{4} * size);
  held.clear();
  // The last slab taken is current; of the other three the first emptied is kept while no
  // other buffer is free, then given back with the rest.
  CHECK_EQ(pool.slabs().slabs, 1u);
  CHECK_EQ(book.live, 1u);
  CHECK_EQ(pool.count(), 1u);
}

TEST_CASE("paged pools: a slab given back on another thread returns its record to its owner") {
  // The default pool is per CPU (per thread, hosted): a record freed on a thread that did
  // not take it goes to its owner's inbox, and the owner takes it back.
  ledger book;
  auto pool = std::make_unique<counted_pool>(2048, counting{&book});
  auto held = take(*pool, 2 * pool->buffers_per_slab()); // two slabs, two records here
  const auto owner_before = vtr::alloc::default_pool::stats();
  std::uint64_t remote = 0;
  std::thread other([&] {
    // A state of this thread's own, so its counters count.
    vtr::alloc::default_pool::deallocate(vtr::alloc::default_pool::allocate(16), 16);
    const std::uint64_t before = vtr::alloc::default_pool::stats().remote_frees;
    held.clear(); // one slab goes back, its record from the first thread
    pool.reset(); // the destructor gives back the other
    remote = vtr::alloc::default_pool::stats().remote_frees - before;
  });
  other.join();
  CHECK_EQ(book.live, 0u);
  CHECK_EQ(remote, 2u);
  CHECK_EQ(vtr::alloc::default_pool::collect(), 2u); // both records home again
  CHECK_EQ(vtr::alloc::default_pool::stats().collected, owner_before.collected + 2);
}

TEST_CASE("paged pools: over the hosted pages, growth and give-back") {
  vtr::paged_buffer_pool<> pool(2048);
  const std::uint32_t n = pool.buffers_per_slab();
  auto first = take(pool, n);
  auto second = take(pool, n);
  CHECK_EQ(pool.slabs().slabs, 2u);
  std::memset(first[0].storage(), 0xab, 2048); // the memory is the caller's to write
  first.clear();
  second.clear();
  CHECK_EQ(pool.slabs().slabs, 1u);
  CHECK_EQ(pool.slabs().given_back, 1u);
  vtr::paged_buffer_pool<> large(128 * 1024);
  auto big = take(large, 3);
  big.clear();
  CHECK_EQ(large.slabs().slabs, 1u);
}

TEST_CASE("paged pools: a Debug build overwrites a buffer that comes back, in any slab") {
  vtr::paged_buffer_pool<> pool(2048);
  auto first = take(pool, pool.buffers_per_slab()); // full, and then not the current slab
  auto second = take(pool, 1);
  for (vtr::lease* lent : {&first[0], &second[0]}) {
    std::byte* const storage = lent->storage();
    std::memset(storage, 0x5a, 2048);
    lent->reset();
#ifdef VTR_DEBUG_FILL
    constexpr std::byte after{vtr::returned_byte};
#else
    constexpr std::byte after{0x5a};
#endif
    CHECK(storage[2047] == after);
    CHECK(storage[64] == after); // past the free list's words
  }
}

TEST_CASE("paged pools: over a span provider, growth and give-back") {
  std::vector<std::byte> region(std::size_t{2} * 1024 * 1024);
  vtr::alloc::span_provider provider(region);
  {
    vtr::paged_buffer_pool<over_provider> pool(2048, over_provider{&provider});
    const std::uint32_t n = pool.buffers_per_slab();
    auto first = take(pool, n);
    auto second = take(pool, n);
    auto third = take(pool, 1);
    const std::size_t slab = std::size_t{2048} * n;
    CHECK_EQ(provider.used(), 3 * slab);
    first.clear();  // kept as the spare: the third slab is short of a slab's worth
    second.clear(); // given back
    CHECK_EQ(provider.used(), 2 * slab);
    vtr::paged_buffer_pool<over_provider> large(128 * 1024, over_provider{&provider});
    auto big = take(large, 2); // two runs of exactly 128 KiB
    CHECK_EQ(provider.used(), 2 * slab + std::size_t{2} * 128 * 1024);
    big.clear();
  }
  CHECK_EQ(provider.used(), 0u);
}

TEST_CASE("paged pools: leases taken through buffer_pool& detach and release as the arena does") {
  ledger book;
  counted_pool pool(4096, counting{&book});
  vtr::buffer_pool& base = pool;
  const std::uint32_t n = pool.buffers_per_slab();
  std::vector<vtr::lease::raw> raws;
  for (std::uint32_t i = 0; i < n + 1; ++i) {
    vtr::lease lent = base.try_acquire();
    REQUIRE(lent);
    CHECK_EQ(base.buffer_size(), 4096u);
    raws.push_back(lent.detach());
  }
  CHECK_EQ(book.takes, 2u); // two slabs
  for (auto& r : raws)
    r.release(r.ctx, r.storage);
  CHECK_EQ(base.stats().live_bytes, 0u);
  CHECK_EQ(book.live, 1u); // one slab
}

TEST_CASE("paged pools: owns() is true for the pool's buffers in every slab only") {
  ledger book;
  counted_pool pool(2048, counting{&book});
  counted_pool other(2048, counting{&book});
  const std::uint32_t n = pool.buffers_per_slab();
  auto first = take(pool, n);
  auto second = take(pool, n);
  auto third = take(pool, 2);
  first[1].reset(); // the first slab is partial, the second full, the third current
  auto foreign = other.try_acquire();
  CHECK(pool.owns(first[0].storage()));
  CHECK(pool.owns(second[0].storage()));
  CHECK(pool.owns(third[0].storage() + 2047));
  CHECK(!pool.owns(foreign.storage()));
  std::byte local{};
  CHECK(!pool.owns(&local));
  CHECK(!static_cast<vtr::buffer_pool&>(pool).owns(first[0].storage()));
}

TEST_CASE("paged pools: releasing a buffer twice panics, small or large") {
  for (std::uint32_t size : {2048u, 128u * 1024}) {
    CHECK(vtr::testing::panics([size] {
      vtr::paged_buffer_pool<> pool(size);
      auto keep = pool.try_acquire(); // the slab stays current and held
      auto r = pool.try_acquire().detach();
      r.release(r.ctx, r.storage);
      r.release(r.ctx, r.storage); // panics
      survived();
    }));
  }
}

TEST_CASE("paged pools: releasing a foreign or misaligned pointer panics") {
  for (std::uint32_t size : {2048u, 128u * 1024}) {
    CHECK(vtr::testing::panics([size] {
      vtr::paged_buffer_pool<> pool(size);
      auto r = pool.try_acquire().detach();
      std::byte local[64];
      r.release(r.ctx, local); // below or above the slab's buffers
      survived();
    }));
    CHECK(vtr::testing::panics([size] {
      vtr::paged_buffer_pool<> pool(size);
      auto r = pool.try_acquire().detach();
      r.release(r.ctx, r.storage + 64);
      survived();
    }));
    CHECK(vtr::testing::panics([size] {
      vtr::paged_buffer_pool<> pool(size);
      vtr::paged_buffer_pool<> other(size);
      auto r = pool.try_acquire().detach();
      auto o = other.try_acquire().detach();
      r.release(r.ctx, o.storage); // another pool's buffer, with this one's slab
      survived();
    }));
  }
}

TEST_CASE("paged pools: a release past the slab's last buffer panics") {
  CHECK(vtr::testing::panics([] {
    vtr::paged_buffer_pool<> pool(2048);
    const std::uint32_t n = pool.buffers_per_slab();
    std::vector<vtr::lease> first;
    for (std::uint32_t i = 0; i < n; ++i)
      first.push_back(pool.try_acquire());
    auto r = first[0].detach();
    // The record (the 48-byte header, then n state bytes) has room for a page of 64-byte
    // buffers' state bytes: the byte after this slab's is unused. Made to read "leased", the
    // pointer just past the slab's last buffer passes the state check: only the range check
    // refuses it.
    REQUIRE(48 + n < vtr::detail::slab_record_bytes);
    static_cast<std::uint8_t*>(r.ctx)[48 + n] = 0x1e; // buffer_pool's leased_state
    r.release(r.ctx, first[n - 1].storage() + 2048);
    survived();
  }));
}

TEST_CASE("paged pools: destroying a pool with leases out panics") {
  CHECK(vtr::testing::panics([] {
    auto pool = std::make_unique<vtr::paged_buffer_pool<>>(2048);
    auto r = pool->try_acquire().detach();
    (void)r;
    pool.reset(); // panics
    survived();
  }));
}

TEST_CASE("paged pools: a buffer size of zero panics") {
  CHECK(vtr::testing::panics([] {
    vtr::paged_buffer_pool<> pool(0);
    survived();
  }));
}

TEST_CASE("paged pools: the destructor gives back the spare when no slab is current") {
  ledger book;
  {
    counted_pool pool(2048, counting{&book});
    auto held = take(pool, pool.buffers_per_slab());
    book.refuse = true;
    CHECK(!pool.try_acquire()); // the full slab leaves current; no other is taken
    held.clear();               // the slab empties with nothing else free: the spare
    CHECK_EQ(book.gives, 0u);
    CHECK_EQ(pool.slabs().slabs, 1u);
  }
  CHECK_EQ(book.live, 0u);
}
